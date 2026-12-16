// Test stub of the DeepFilterNet bridge (used only where the Rust library is not built).
// Energy-based "mask": quiet frames -> 0, loud frames -> 1.
#include "kc_dfn.h"
#include <cmath>
#include <new>
struct KcDfn { int dummy; };
extern "C" {
KcDfn* kc_dfn_create (void) { return new (std::nothrow) KcDfn {}; }
void   kc_dfn_destroy (KcDfn* s) { delete s; }
size_t kc_dfn_hop (const KcDfn*) { return 480; }
size_t kc_dfn_num_bands (const KcDfn*) { return 32; }
size_t kc_dfn_band_widths (const KcDfn*, uint32_t*) { return 0; }
float  kc_dfn_process (KcDfn*, const float* in, float* g)
{
    double e = 0; for (int i = 0; i < 480; ++i) e += (double) in[i] * in[i];
    const double db = 10.0 * std::log10 (e / 480.0 + 1e-20);
    const float m = (float) std::fmin (1.0, std::fmax (0.0, (db + 45.0) / 15.0));
    for (int b = 0; b < 32; ++b) g[b] = m;
    return (float) db + 30.0f;
}
}
extern "C" int32_t kc_dfn_selftest (const float* in, float* out, size_t n) { for (size_t i = 0; i < n; ++i) out[i] = in[i]; return 0; }
extern "C" float kc_dfn_keep (const KcDfn*) { return 1.0f; }
extern "C" size_t kc_dfn_fine_gains (const KcDfn*, float* out, size_t max) { for (size_t i = 0; i < max; ++i) out[i] = 1.0f; return max; }
// 2.15 side-chain reference (stub: counts frames that received a 3/4 reference)
int kc_stub_ref_frames = 0, kc_stub_null_frames = 0;
extern "C" int32_t kc_dfn_has_ref (const KcDfn*) { return 1; }
extern "C" int32_t kc_dfn_ok (const KcDfn*) { return 1; }
extern "C" void kc_dfn_set_ref (KcDfn*, const float* r) { if (r) ++kc_stub_ref_frames; else ++kc_stub_null_frames; }
extern "C" size_t kc_dfn_last_error (char* out, size_t max) { if (max) out[0] = 0; return 0; }
extern "C" void kc_dfn_set_thresholds (KcDfn*, float, float, float) {}
