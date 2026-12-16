#pragma once
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
typedef struct KcDfn KcDfn;
KcDfn* kc_dfn_create (void);
void   kc_dfn_destroy (KcDfn*);
size_t kc_dfn_hop (const KcDfn*);
size_t kc_dfn_num_bands (const KcDfn*);
size_t kc_dfn_band_widths (const KcDfn*, uint32_t* out);
float  kc_dfn_process (KcDfn*, const float* input, float* gains);
float  kc_dfn_keep (const KcDfn*);
size_t kc_dfn_fine_gains (const KcDfn*, float* out, size_t max);
int32_t kc_dfn_has_ref (const KcDfn*);
int32_t kc_dfn_ok (const KcDfn*);   /* 2.18: 0 = network panicked, pass-through */
void   kc_dfn_set_ref (KcDfn*, const float* reference); /* NULL = no reference this hop */
size_t kc_dfn_last_error (char* out, size_t max);
void   kc_dfn_set_thresholds (KcDfn*, float min_db, float max_erb, float max_df);
int32_t kc_dfn_selftest (const float* in, float* out, size_t n);
#ifdef __cplusplus
}
#endif
