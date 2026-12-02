#pragma once
#include "frame_cache.h"
#include "../third_party/lz4/lz4.h"

/* FrameLz4 stores SHA-256 of the encoded block. Checking the compact bytes
   before decoding keeps integrity validation proportional to the file size. */
static BOOL playback_block_size(DWORD bytes,DWORD packed) {
    return bytes && bytes<=LZ4_MAX_INPUT_SIZE && packed &&
           packed<=(DWORD)LZ4_compressBound((int)bytes);
}
static BOOL decode_playback_block(const Header *header,const BYTE *packed,BYTE *out,DWORD bytes) {
    BYTE checksum[32];
    return playback_block_size(bytes,header->size) && sha(packed,header->size,checksum) &&
           !memcmp(checksum,header->digest,sizeof checksum) &&
           LZ4_decompress_safe((const char*)packed,(char*)out,(int)header->size,(int)bytes)==(int)bytes;
}
static BOOL encode_playback_block(Header *header,const BYTE *pixels,DWORD bytes,BYTE *packed,int capacity) {
    if(!bytes || bytes>LZ4_MAX_INPUT_SIZE || capacity<=0)return FALSE;
    int n=LZ4_compress_default((const char*)pixels,(char*)packed,(int)bytes,capacity);
    if(!n || !sha(packed,(DWORD)n,header->digest))return FALSE;
    header->magic=FrameLz4;header->size=(DWORD)n;return TRUE;
}
