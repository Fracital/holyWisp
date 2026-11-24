/*
 * src/common/aead_internal.h - the part of src/common/aead.c that tests reach past the contract
 * (holywisp/aead.h): which ChaCha20, Poly1305 and AES-GCM kernels run, so that one test binary holds
 * every kernel the target has to the same vectors, whatever CPU runs it. Nothing outside tests/
 * includes this.
 */
#ifndef HOLYWISP_COMMON_AEAD_INTERNAL_H
#define HOLYWISP_COMMON_AEAD_INTERNAL_H

// With on set, ChaCha20 and Poly1305 use their base kernels (four blocks in the compiler's
// generic vectors) and AES and GCM the bitsliced code from the next call on, on every thread, and
// hw_aes128gcm_hw answers 0; with on clear, the CPU chooses again (AVX2 and AES-NI on x86-64 when
// it has them). Returns 1 when this CPU has a kernel other than the base one,
// so that forcing the base changes what runs, and 0 when the base kernel is all there is. Not
// for use while another thread is sealing or opening: a call that is under way may use either.
int hw_aead_force_base_kernels(int on);

// With on set, AES-128-GCM keeps to the 128-bit AES-NI and PCLMULQDQ kernel where the CPU also has
// VAES and VPCLMULQDQ (whose kernel it uses otherwise); with on clear, the CPU chooses again.
// Returns 1 when this CPU has the 256-bit kernel, so that forcing changes what runs. The same
// caveat about other threads as above.
int hw_aead_force_aesni_kernel(int on);

#endif
