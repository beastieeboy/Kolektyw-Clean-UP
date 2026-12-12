//! DeepFilterNet3 (low-latency, zero look-ahead) used ONLY as a mask estimator.
//! The audio itself is never processed here: the host plugin applies the 32 ERB
//! gains with a zero-latency minimum-phase filter bank.

use df::tract::*;

pub struct KcDfn {
    m: DfTract,
    ana: df::DFState,          // parallel analysis = the network's noisy spectrum
    noisy: Vec<df::Complex32>,
    scratch: Vec<f32>,
    keep: f32,   // fraction of 200..5000 Hz energy the network keeps in the last frame
}

/// Full DeepFilterNet3 (ERB mask + deep-filter stage) runs on the side chain.
/// The per-band gain is measured as sqrt(E_enhanced / E_noisy) in each ERB band,
/// so the deep-filter stage (which does most of the work below 4.8 kHz) is captured too.
#[no_mangle]
pub extern "C" fn kc_dfn_create() -> *mut KcDfn {
    // lsnr range of the model is [-15, 35]: never force a zero mask, always run both stages
    // unless the frame is clean (> 35 dB); the deep-filter stage is skipped above 12 dB (CPU).
    let rp = RuntimeParams::default_with_ch(1)
        .with_thresholds(-15.0, 35.0, 12.0)
        .with_post_filter(0.0);
    match DfTract::new(kc_params(), &rp) {
        Ok(m) => {
            let ana = df::DFState::new(m.sr, m.fft_size, m.hop_size, m.nb_erb, m.min_nb_erb_freqs);
            let n = m.n_freqs;
            let hop = m.hop_size;
            Box::into_raw(Box::new(KcDfn { m, ana, noisy: vec![df::Complex32::default(); n], scratch: vec![0.0; hop], keep: 1.0 }))
        }
        Err(_) => std::ptr::null_mut(),
    }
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
    st.as_ref().map(|s| s.m.nb_erb).unwrap_or(0)
}

/// FFT bins per ERB band (960-point FFT at 48 kHz => 50 Hz per bin).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_band_widths(st: *const KcDfn, out: *mut u32) -> usize {
    let Some(s) = st.as_ref() else { return 0 };
    let erb = &s.m.df_states[0].erb;
    for (i, w) in erb.iter().enumerate() {
        *out.add(i) = *w as u32;
    }
    erb.len()
}

/// One hop of mono audio at 48 kHz in, 32 ERB gains (0..1) out. Returns local SNR (dB).
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_process(st: *mut KcDfn, input: *const f32, gains: *mut f32) -> f32 {
    let Some(s) = st.as_mut() else { return 0.0 };
    let hop = s.m.hop_size;
    let nb = s.m.nb_erb;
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
    lsnr
}

/// Fraction (0..1) of the 200..5000 Hz energy the network kept in the last processed frame.
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_keep(st: *const KcDfn) -> f32 {
    st.as_ref().map(|s| s.keep).unwrap_or(1.0)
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

/// Kolektyw fine-tuned DeepFilterNet3 LL weights (live singing, 12.12.2026), same layout/opset as the original.
fn kc_params() -> DfParams {
    DfParams::from_bytes(include_bytes!("../models/DeepFilterNet3_ll_kolektyw.tar.gz"))
        .unwrap_or_else(|_| DfParams::default())
}
