//! DeepFilterNet3 (low-latency, zero look-ahead) used ONLY as a mask estimator.
//! The audio itself is never processed here: the host plugin applies the 32 ERB
//! gains with a zero-latency minimum-phase filter bank.

mod dftract;
use dftract::*;

pub struct KcDfn {
    m: DfTract,
    ana: df::DFState,          // parallel analysis = the network's noisy spectrum
    noisy: Vec<df::Complex32>,
    scratch: Vec<f32>,
    fine: Vec<f32>,  // per-bin gain |enh|/|noisy| (50 Hz bins), last frame
    keep: f32,   // fraction of 200..5000 Hz energy the network keeps in the last frame
    dead: bool,  // 2.18: a panic happened inside the network -> stay in pass-through, never touch it again
}

/// Full DeepFilterNet3 (ERB mask + deep-filter stage) runs on the side chain.
/// The per-band gain is measured as sqrt(E_enhanced / E_noisy) in each ERB band,
/// so the deep-filter stage (which does most of the work below 4.8 kHz) is captured too.
#[no_mangle]
pub extern "C" fn kc_dfn_create() -> *mut KcDfn {
    // 2.18: a panic must never cross the C boundary (that aborts the whole DAW)
    match std::panic::catch_unwind(create_impl) {
        Ok(p) => p,
        Err(_) => { if let Ok(mut g) = LAST_ERR.lock() { *g = "panic while loading the model\0".into(); } std::ptr::null_mut() }
    }
}

fn create_impl() -> *mut KcDfn {
    // lsnr range of the model is [-15, 35]: never force a zero mask, always run both stages
    // unless the frame is clean (> 35 dB); the deep-filter stage is skipped above 12 dB (CPU).
    let rp = RuntimeParams::default_with_ch(1)
        .with_thresholds(-15.0, 35.0, 12.0)
        .with_post_filter(0.0);
    match DfTract::new(kc_params(), &rp) {
        Ok(m) => {
            // 2.24: the plugin always gets 32 ERB band gains (its meter/band path is 32 wide), whatever nb_erb the
            // model uses (hi-res models: nb_erb 48, nb_df 192) - this analysis state is separate from the model's
            let ana = df::DFState::new(m.sr, m.fft_size, m.hop_size, 32, m.min_nb_erb_freqs);
            let n = m.n_freqs;
            let hop = m.hop_size;
            Box::into_raw(Box::new(KcDfn { m, ana, noisy: vec![df::Complex32::default(); n], scratch: vec![0.0; hop], fine: vec![1.0; n], keep: 1.0, dead: false }))
        }
        Err(e) => {
            if let Ok(mut g) = LAST_ERR.lock() { *g = format!("{:?}\0", e); }
            std::ptr::null_mut()
        }
    }
}

static LAST_ERR: std::sync::Mutex<String> = std::sync::Mutex::new(String::new());

/// Diagnostics: text of the last kc_dfn_create error (NUL-terminated, copied into out).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_last_error(out: *mut u8, max: usize) -> usize {
    let Ok(g) = LAST_ERR.lock() else { return 0 };
    let b = g.as_bytes();
    let n = b.len().min(max.saturating_sub(1));
    std::ptr::copy_nonoverlapping(b.as_ptr(), out, n);
    *out.add(n) = 0;
    n
}

#[no_mangle]
pub unsafe extern "C" fn kc_dfn_destroy(st: *mut KcDfn) {
    if !st.is_null() {
        drop(Box::from_raw(st));
    }
}

#[no_mangle]
pub unsafe extern "C" fn kc_dfn_hop(st: *const KcDfn) -> usize {
    st.as_ref().map(|s| s.m.hop_size).unwrap_or(0)
}

#[no_mangle]
pub unsafe extern "C" fn kc_dfn_num_bands(st: *const KcDfn) -> usize {
    st.as_ref().map(|s| s.ana.erb.len()).unwrap_or(0)
}

/// FFT bins per ERB band (960-point FFT at 48 kHz => 50 Hz per bin).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_band_widths(st: *const KcDfn, out: *mut u32) -> usize {
    let Some(s) = st.as_ref() else { return 0 };
    let erb = &s.ana.erb;
    for (i, w) in erb.iter().enumerate() {
        *out.add(i) = *w as u32;
    }
    erb.len()
}

/// One hop of mono audio at 48 kHz in, 32 ERB gains (0..1) out. Returns local SNR (dB).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_process(st: *mut KcDfn, input: *const f32, gains: *mut f32) -> f32 {
    let Some(s) = st.as_mut() else { return 0.0 };
    let nb = s.ana.erb.len();
    if s.dead { std::slice::from_raw_parts_mut(gains, nb).iter_mut().for_each(|o| *o = 1.0); s.keep = 1.0; return 40.0; }
    let sp = s as *mut KcDfn as usize;
    let r = std::panic::catch_unwind(move || process_impl(&mut *(sp as *mut KcDfn), input, gains));
    match r {
        Ok(l) => l,
        Err(_) => {
            s.dead = true;
            if let Ok(mut g) = LAST_ERR.lock() { *g = "panic inside the network (pass-through)\0".into(); }
            std::slice::from_raw_parts_mut(gains, nb).iter_mut().for_each(|o| *o = 1.0);
            s.fine.iter_mut().for_each(|f| *f = 1.0);
            s.keep = 1.0;
            40.0
        }
    }
}

/// 2.18: 1 = network healthy, 0 = it panicked (plugin passes audio through and shows MODEL ERROR).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_ok(st: *const KcDfn) -> i32 {
    st.as_ref().map(|s| (!s.dead) as i32).unwrap_or(0)
}

unsafe fn process_impl(s: &mut KcDfn, input: *const f32, gains: *mut f32) -> f32 {
    let hop = s.m.hop_size;
    let nb = s.ana.erb.len();
    let inp = std::slice::from_raw_parts(input, hop);
    let out = std::slice::from_raw_parts_mut(gains, nb);

    s.ana.analysis(inp, &mut s.noisy);
    let x = ndarray::ArrayView2::from_shape((1, hop), inp).unwrap();
    let y = ndarray::ArrayViewMut2::from_shape((1, hop), &mut s.scratch[..]).unwrap();
    let lsnr = match s.m.process(x, y) {
        Ok(l) => l,
        Err(_) => { out.iter_mut().for_each(|o| *o = 1.0); return 0.0; }
    };
    let Ok(spec) = s.m.spec_buf.to_array_view::<f32>() else { out.iter_mut().for_each(|o| *o = 1.0); return lsnr };
    let Some(enh) = spec.as_slice() else { out.iter_mut().for_each(|o| *o = 1.0); return lsnr };
    let enh = as_slice_complex(enh);
    let mut k = 0usize;
    let (mut ke, mut kx) = (0.0f32, 0.0f32);
    for (b, &w) in s.ana.erb.iter().enumerate() {
        let w = w as usize;
        let (mut en, mut ex) = (0.0f32, 0.0f32);
        for i in k..(k + w).min(enh.len()) {
            ex += s.noisy[i].norm_sqr();
            en += enh[i].norm_sqr();
        }
        if k >= 4 && k < 100 { ke += en.min(ex); kx += ex; }
        k += w;
        out[b] = if ex < 1e-12 { 1.0 } else { (en / ex).sqrt().clamp(0.0, 1.0) };
    }
    s.keep = if kx < 1e-12 { 0.0 } else { ke / kx };
    for i in 0..s.fine.len().min(enh.len()) {
        let ex = s.noisy[i].norm_sqr();
        s.fine[i] = if ex < 1e-14 { 1.0 } else { (enh[i].norm_sqr() / ex).sqrt().clamp(0.0, 1.0) };
    }
    lsnr
}

/// 2.10 FFT mode: per-bin gains of the last frame (481 bins, 50 Hz each). Returns bins written.
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_fine_gains(st: *const KcDfn, out: *mut f32, max: usize) -> usize {
    let Some(s) = st.as_ref() else { return 0 };
    let n = s.fine.len().min(max);
    std::ptr::copy_nonoverlapping(s.fine.as_ptr(), out, n);
    n
}

/// Fraction (0..1) of the 200..5000 Hz energy the network kept in the last processed frame.
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_keep(st: *const KcDfn) -> f32 {
    st.as_ref().map(|s| s.keep).unwrap_or(1.0)
}

/// Diagnostics/tuning: stage thresholds (local SNR dB). Below min_db -> zero mask, above max_erb -> no
/// processing, above max_df -> deep-filter stage skipped. Big values (-100/100/100) = always the full network.
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_set_thresholds(st: *mut KcDfn, min_db: f32, max_erb: f32, max_df: f32) {
    let Some(s) = st.as_mut() else { return };
    s.m.min_db_thresh = min_db;
    s.m.max_db_erb_thresh = max_erb;
    s.m.max_db_df_thresh = max_df;
}

/// 2.15: does the loaded network take a side-chain reference (ref_erb / ref_spec)?
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_has_ref(st: *const KcDfn) -> i32 {
    st.as_ref().map(|s| s.m.has_ref as i32).unwrap_or(0)
}

/// 2.15: one hop of the 3/4 side-chain (band without the vocal, mono, 48 kHz) for the NEXT
/// kc_dfn_process call. NULL = no reference this hop (zeros are fed, as in training).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_set_ref(st: *mut KcDfn, reference: *const f32) {
    let Some(s) = st.as_mut() else { return };
    if s.dead { return; }
    let hop = s.m.hop_size;
    let r = if reference.is_null() { None } else { Some(std::slice::from_raw_parts(reference, hop)) };
    let sp = s as *mut KcDfn as usize;
    if std::panic::catch_unwind(move || (&mut *(sp as *mut KcDfn)).m.set_ref(r)).is_err() {
        s.dead = true;
        if let Ok(mut g) = LAST_ERR.lock() { *g = "panic in the 3/4 reference (pass-through)\0".into(); }
    }
}

/// Diagnostics: run the stock libDF enhancement (DfTract::process) over a mono buffer.
/// Output has the model's own latency. Returns 0 on success.
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_selftest(input: *const f32, output: *mut f32, n: usize) -> i32 {
    let rp = RuntimeParams::default_with_ch(1);
    let Ok(mut m) = DfTract::new(kc_params(), &rp) else { return -1 };
    let hop = m.hop_size;
    let inp = std::slice::from_raw_parts(input, n);
    let out = std::slice::from_raw_parts_mut(output, n);
    let mut i = 0;
    while i + hop <= n {
        let x = ndarray::ArrayView2::from_shape((1, hop), &inp[i..i + hop]).unwrap();
        let y = ndarray::ArrayViewMut2::from_shape((1, hop), &mut out[i..i + hop]).unwrap();
        if m.process(x, y).is_err() { return -2; }
        i += hop;
    }
    0
}

/// 2.15: "BE 0.7" = 70 % B (free data + side-chain 3/4) + 30 % E, the network used in the
/// blind listening rounds of 14.12. Encoder has extra inputs ref_erb / ref_spec.
fn kc_params() -> DfParams {
    DfParams::from_bytes(include_bytes!("../models/DeepFilterNet3_ll_kolektyw_BE_70B_30E.tar.gz"))
        .expect("Could not load the Kolektyw BE model")
}
