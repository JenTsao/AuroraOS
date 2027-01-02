/* Real public-domain Ed25519 implementation (orlp/ed25519) compiled as a
 * single translation unit so every existing AuroraOS build target and test
 * compiling 3rdparty/ed25519/ed25519.c gets real RFC-8032-compatible Ed25519
 * verification and signing with zero OS RNG dependencies (ED25519_NO_SEED). */

#define ED25519_NO_SEED 1
#define ED25519_DECLSPEC

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif

#include "orlp/ed25519.h"
#include "orlp/fe.c"
#include "orlp/ge.c"

/* fe.c and sc.c both define static helpers named load_3 / load_4. */
#define load_3 orlp_sc_load_3
#define load_4 orlp_sc_load_4
#include "orlp/sc.c"
#undef load_3
#undef load_4

#include "orlp/sha512.c"
#include "orlp/keypair.c"
#include "orlp/sign.c"

/* Wrap orlp's ed25519_verify to reject all-zero / identity public keys
 * (prevents small-order 0*B - h*0 == 0 forgery when key is uninitialized). */
#define ed25519_verify orlp_ed25519_verify
#include "orlp/verify.c"
#undef ed25519_verify

int ed25519_verify(const unsigned char *signature,
                   const unsigned char *message,
                   size_t message_len,
                   const unsigned char *public_key) {
    if (!signature || !public_key) {
        return 0;
    }
    unsigned char pub_or = 0;
    for (size_t i = 0; i < 32; ++i) {
        pub_or |= public_key[i];
    }
    if (pub_or == 0) {
        return 0;
    }
    return orlp_ed25519_verify(signature, message, message_len, public_key);
}

#if defined(__GNUC__) || defined(__clang__)
#pragma GCC diagnostic pop
#endif
