// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "tesla_port/route_monitor.hpp"
#include <mbedtls/ecdh.h>
#include <mbedtls/gcm.h>
#include <mbedtls/md.h>
#include <mbedtls/sha1.h>
#include <mbedtls/sha256.h>
#include <mbedtls/platform_util.h>
#include <esp_system.h>

namespace route_monitor {
struct Crypto {
  static void random(uint8_t* p,size_t n){esp_fill_random(p,n);}
  static int rng(void*,uint8_t* p,size_t n){random(p,n);return 0;}
  static void wipe(void* p,size_t n){mbedtls_platform_zeroize(p,n);}

  struct Curve {
    mbedtls_ecp_group group;
    mbedtls_ecp_point point;
    mbedtls_mpi d;
    Curve(){mbedtls_ecp_group_init(&group);mbedtls_ecp_point_init(&point);mbedtls_mpi_init(&d);}
    ~Curve(){mbedtls_mpi_free(&d);mbedtls_ecp_point_free(&point);mbedtls_ecp_group_free(&group);}
    bool init(){return mbedtls_ecp_group_load(&group,MBEDTLS_ECP_DP_SECP256R1)==0;}
    bool load(Bytes key){
      return key.n==32&&!mbedtls_mpi_read_binary(&d,key.p,key.n)&&!mbedtls_ecp_check_privkey(&group,&d);
    }
  };
  static bool identity(uint8_t* key,uint8_t* pub,bool create){
    Curve c;size_t n=0;
    if(!c.init())return false;
    if(create){
      if(mbedtls_ecp_gen_keypair(&c.group,&c.d,&c.point,rng,nullptr)||mbedtls_mpi_write_binary(&c.d,key,32))return false;
    }else if(!c.load({key,32})||mbedtls_ecp_mul(&c.group,&c.point,&c.d,&c.group.G,rng,nullptr))return false;
    return !mbedtls_ecp_point_write_binary(&c.group,&c.point,MBEDTLS_ECP_PF_UNCOMPRESSED,&n,pub,65)&&n==65;
  }
  static bool derive(Bytes key,Bytes pub,uint8_t* out){
    Curve c;
    if(!c.init()||!c.load(key)||mbedtls_ecp_point_read_binary(&c.group,&c.point,pub.p,pub.n)||
       mbedtls_ecp_check_pubkey(&c.group,&c.point))return false;
    mbedtls_mpi x;mbedtls_mpi_init(&x);
    uint8_t shared[32],digest[20];
    // The SDK defines the AES-128 key as the first 16 bytes of SHA1(ECDH-X).
    bool ok=!mbedtls_ecdh_compute_shared(&c.group,&x,&c.point,&c.d,rng,nullptr)&&
      !mbedtls_mpi_write_binary(&x,shared,32)&&!mbedtls_sha1_ret(shared,32,digest);
    mbedtls_mpi_free(&x);
    if(ok)std::memcpy(out,digest,16);
    wipe(shared,sizeof shared);wipe(digest,sizeof digest);return ok;
  }
  static bool verify(const uint8_t* key,Bytes meta,Bytes payload,Bytes mac){
    const auto* md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
    mbedtls_md_context_t ctx;mbedtls_md_init(&ctx);
    const uint8_t label[]="session info";
    uint8_t subkey[32],tag[32];
    bool ok=mac.n==32&&md&&!mbedtls_md_hmac(md,key,16,label,sizeof(label)-1,subkey)&&
      !mbedtls_md_setup(&ctx,md,1)&&!mbedtls_md_hmac_starts(&ctx,subkey,32)&&
      !mbedtls_md_hmac_update(&ctx,meta.p,meta.n)&&!mbedtls_md_hmac_update(&ctx,payload.p,payload.n)&&
      !mbedtls_md_hmac_finish(&ctx,tag);
    if(ok){
      volatile unsigned mismatch=0;
      for(size_t i=0;i<32;++i)mismatch|=mac.p[i]^tag[i];
      ok=mismatch==0;
    }
    mbedtls_md_free(&ctx);wipe(subkey,sizeof subkey);wipe(tag,sizeof tag);return ok;
  }
  static bool gcm(const uint8_t* key,const uint8_t* nonce,Bytes meta,Bytes input,uint8_t* output,
                  const uint8_t* received,uint8_t* generated){
    mbedtls_gcm_context ctx;mbedtls_gcm_init(&ctx);uint8_t aad[32];
    bool ok=!mbedtls_sha256_ret(meta.p,meta.n,aad,0)&&!mbedtls_gcm_setkey(&ctx,MBEDTLS_CIPHER_ID_AES,key,128);
    if(ok&&received)ok=!mbedtls_gcm_auth_decrypt(&ctx,input.n,nonce,12,aad,32,received,16,input.p,output);
    else if(ok)ok=!mbedtls_gcm_crypt_and_tag(&ctx,MBEDTLS_GCM_ENCRYPT,input.n,nonce,12,aad,32,input.p,output,16,generated);
    mbedtls_gcm_free(&ctx);return ok;
  }
  static bool encrypt(const uint8_t* k,const uint8_t* iv,Bytes m,Bytes p,uint8_t* c,uint8_t* t){
    return gcm(k,iv,m,p,c,nullptr,t);
  }
  static bool decrypt(const uint8_t* k,const uint8_t* iv,Bytes m,Bytes c,const uint8_t* t,uint8_t* p){
    return gcm(k,iv,m,c,p,t,nullptr);
  }
};
} // namespace route_monitor
