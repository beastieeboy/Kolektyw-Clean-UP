//! DeepFilterNet3 (low-latency, zero look-ahead) used ONLY as a mask estimator.
//! The audio itself is never processed here: the host plugin applies the 32 ERB
//! gains with a zero-latency minimum-phase filter bank.

use df::tract::*;

pub struct KcDfn {
    m: DfTract,
}

#[no_mangle]
pub extern "C" fn kc_dfn_create() -> *mut KcDfn {
    // lsnr < -15 dB -> pure noise (zero mask); > 35 dB -> clean (unity).
    // max_db_df_thresh = -100 => the deep-filter decoder is never run (only ERB gains needed).
    let rp = RuntimeParams::default_with_ch(1)
        .with_atten_lim(100.0)
        .with_thresholds(-15.0, 35.0, -100.0)
        .with_post_filter(0.0);
    match DfTract::new(DfParams::default(), &rp) {
        Ok(m) => Box::into_raw(Box::new(KcDfn { m })),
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

    let ok = (|| -> Option<f32> {
        {
            let mut spec = s.m.spec_buf.to_array_view_mut::<f32>().ok()?;
            let slice = spec.as_slice_mut()?;
            s.m.df_states[0].analysis(inp, as_slice_mut_complex(slice));
        }
        let (lsnr, m, _coefs) = s.m.process_raw().ok()?;
        match m {
            Some(t) => {
                let v = t.as_slice::<f32>().ok()?;
                for (o, g) in out.iter_mut().zip(v.iter()) {
                    *o = g.clamp(0.0, 1.0);
                }
            }
            None => out.iter_mut().for_each(|o| *o = 1.0),
        }
        Some(lsnr)
    })();
    match ok {
        Some(l) => l,
        None => {
            out.iter_mut().for_each(|o| *o = 1.0);
            0.0
        }
    }
}

/// Diagnostics: run the stock libDF enhancement (DfTract::process) over a mono buffer.
/// Output has the model's own latency. Returns 0 on success.
#[no_mangle]
pub unsafe extern "C" fn kc_dfn_selftest(input: *const f32, output: *mut f32, n: usize) -> i32 {
    let rp = RuntimeParams::default_with_ch(1);
    let Ok(mut m) = DfTract::new(DfParams::default(), &rp) else { return -1 };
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
