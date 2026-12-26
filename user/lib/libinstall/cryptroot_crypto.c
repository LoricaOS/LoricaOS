#include "cryptroot_crypto.h"
#include "libinstall.h"
#include <string.h>

static void hmac(const br_hmac_key_context *key, const uint8_t *msg,
                 uint32_t len, uint8_t out[32])
{
    br_hmac_context ctx;
    br_hmac_init(&ctx, key, 32);
    br_hmac_update(&ctx, msg, len);
    br_hmac_out(&ctx, out);
    install_wipe(&ctx, sizeof(ctx));
}

void install_pbkdf2(const uint8_t *pw,uint32_t plen,const uint8_t salt[16],uint32_t rounds,uint8_t key[64])
{
    /* Precompute the keyed inner/outer states once, not twice per round. */
    br_hmac_key_context prf;
    br_hmac_key_init(&prf, &br_sha256_vtable, pw, plen);
    uint8_t msg[20],u[32],t[32];memcpy(msg,salt,16);if(!rounds)rounds=1;
    for(uint32_t block=1;block<=2;block++){
        msg[16]=block>>24;msg[17]=block>>16;msg[18]=block>>8;msg[19]=block;
        hmac(&prf,msg,20,u);memcpy(t,u,32);
        for(uint32_t r=1;r<rounds;r++){hmac(&prf,u,32,u);for(int i=0;i<32;i++)t[i]^=u[i];}
        memcpy(key+32*(block-1),t,32);
    }
    install_wipe(&prf, sizeof(prf));
    install_wipe(u, sizeof(u));
    install_wipe(t, sizeof(t));
}

void install_key_verifier(const uint8_t key[64],uint8_t out[32])
{
    static const uint8_t label[]="LoricaOS encrypted root";
    br_hmac_key_context prf;
    br_hmac_key_init(&prf, &br_sha256_vtable, key, 64);
    hmac(&prf, label, sizeof(label)-1, out);
    install_wipe(&prf, sizeof(prf));
}

void install_xts_init(install_xts_ctx_t *ctx,const uint8_t key[64])
{
    /* BearSSL checks both build and CPU support. Keep the constant-time
     * software primitive for hosts without AES instructions. */
    const br_block_cbcenc_class *enc = br_aes_x86ni_cbcenc_get_vtable();
    const br_block_cbcdec_class *dec = br_aes_x86ni_cbcdec_get_vtable();
    if (!enc) enc = &br_aes_ct64_cbcenc_vtable;
    if (!dec) dec = &br_aes_ct64_cbcdec_vtable;
    enc->init(&ctx->data_enc.vtable, key, 32);
    dec->init(&ctx->data_dec.vtable, key, 32);
    enc->init(&ctx->tweak_enc.vtable, key + 32, 32);
}

static void aes_enc(const br_aes_gen_cbcenc_keys *ctx,uint8_t block[16])
{ uint8_t iv[16]={0};ctx->vtable->run(&ctx->vtable,iv,block,16); }
static void aes_dec(const br_aes_gen_cbcdec_keys *ctx,uint8_t block[16])
{ uint8_t iv[16]={0};ctx->vtable->run(&ctx->vtable,iv,block,16); }
static void mulx(uint8_t *t){uint8_t carry=0;for(int i=0;i<16;i++){uint8_t n=t[i]>>7;t[i]=(uint8_t)((t[i]<<1)|carry);carry=n;}if(carry)t[0]^=0x87;}

void install_xts(install_xts_ctx_t *ctx,uint8_t *data,uint32_t len,uint64_t sector,int encrypt)
{
    uint8_t tweak[16]={0};for(int i=0;i<8;i++)tweak[i]=(uint8_t)(sector>>(8*i));aes_enc(&ctx->tweak_enc,tweak);
    for(uint32_t off=0;off+16<=len;off+=16){for(int i=0;i<16;i++)data[off+i]^=tweak[i];if(encrypt)aes_enc(&ctx->data_enc,data+off);else aes_dec(&ctx->data_dec,data+off);for(int i=0;i<16;i++)data[off+i]^=tweak[i];mulx(tweak);}
    install_wipe(tweak,sizeof(tweak));
}
