# SPDX-FileCopyrightText: Copyright (c) 2026 RAKwireless
# SPDX-License-Identifier: Apache-2.0
"""Host regression of the Service verifier with fake flash and current version.
Run: python tools/tests/test_fuota_service_verify.py
"""

from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / 'src/lorawan/services/fuota'
service = (SOURCE / 'lorawan_fuota.c').read_text()
start = service.index('static enum fuota_hdr_result verify_stored(')
end = service.index('\nstatic int delta_area_read', start)
verifier = service[start:end]

HARNESS = r'''
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include "fuota_header.h"
#define FUOTA_HDR_LEN FUOTA_HDR_LEN_V1
#define RZI_ERR_IO 1012
struct flash_area { int unused; };
struct hdr_payload_source { const struct flash_area *area; };
static unsigned char raw_header[32], payload[4] = {1,2,3,4};
static unsigned char local_device_code = 3;
static size_t received_payload;
static int version_error;
static int read_current_version(unsigned char out[4]) {
    memset(out, 0, 4); out[0] = 2; return version_error;
}
static int hdr_payload_read(void *ctx, size_t off, void *out, size_t n) {
    (void)ctx; if(off < 32 || off + n > 36) return -1;
    memcpy(out, payload + off - 32, n); return 0;
}
static int stored_payload_length(const struct flash_area *area, size_t pkg_size, bool upgrade,
                                 size_t *out) {
    (void)area; (void)pkg_size; (void)upgrade; *out = 4; return 0;
}
static int flash_area_read(const struct flash_area *area, long off, void *dst, size_t len) {
    (void)area;
    if (off != 4 || len != 32) return -1;
    memcpy(dst, raw_header, len);
    return 0;
}
'''
CASES = r'''
static void valid(int delta) {
    unsigned crc;
    memset(raw_header, 0, 32);
    memcpy(raw_header, "@RAK", 4);
    raw_header[4]=1; raw_header[6]=32; raw_header[8]=3;
    raw_header[20]=delta; raw_header[21]=delta;
    raw_header[16]=delta ? 2 : 0; raw_header[24]=4;
    crc=fuota_crc32_update(0xffffffffU,payload,4)^0xffffffffU;
    for(int i=0;i<4;i++) raw_header[28+i]=(unsigned char)(crc>>(8*i));
    version_error=0;
}
int main(void) {
    struct flash_area area;
    for(int delta=0; delta<=1; delta++) {
        valid(delta); assert(verify_stored(&area,36,!delta)==FUOTA_HDR_OK);
        raw_header[4]=2; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_VERSION);
        valid(delta); raw_header[6]=31; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_LENGTH);
        valid(delta); raw_header[8]=4; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_PRODUCT);
        valid(delta); raw_header[24]=5; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_SIZE);
        valid(delta); raw_header[28]^=1; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_CRC);
        valid(delta); raw_header[16]=9; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_BASE);
        valid(delta); raw_header[20]=!delta; assert(verify_stored(&area,36,!delta)==FUOTA_HDR_KIND);
    }
    valid(1); version_error=-1; assert(verify_stored(&area,36,0)==FUOTA_HDR_IO);
    valid(0); raw_header[0]=0; assert(verify_stored(&area,36,1)==FUOTA_HDR_NONE);
    puts("Service verifier: full/delta positive and negative cases passed");
}
'''


def test_service_verifier():
    # Check the closeout gate before testing the verification function below.
    finish = service[
        service.index('static void finish_window_locked(') : service.index(
            'static uint8_t fuota_area_for_descriptor('
        )
    ]
    assert finish.index('FULL_WINDOW_CLOSING') < finish.index('k_mutex_unlock')
    assert finish.index('verify_stored(slot, session_bytes, target_upgrade)') < finish.index(
        'round.full_window = FULL_WINDOW_EXCHANGE'
    )
    exchange = finish[finish.index('static bool process_exchange_locked(') :]
    assert exchange.index('if (!round.image_committed)') < exchange.index(
        'reboot_without_swap_locked(true)'
    )
    assert (
        exchange.index('if (round.rejection_reason != RZI_FUOTA_REASON_NONE)')
        < exchange.index('reboot_without_swap_locked(false)')
        < exchange.index('stage_delta_locked(session_bytes)')
    )
    compiler = shutil.which('gcc') or ROOT.parent / 'build/host-toolchain/w64devkit/bin/gcc.exe'
    with tempfile.TemporaryDirectory() as tmp:
        c = Path(tmp) / 'service_verify.c'
        exe = Path(tmp) / 'service_verify.exe'
        c.write_text(HARNESS + verifier + CASES)
        subprocess.run(
            [
                str(compiler),
                '-std=c11',
                '-Wall',
                '-Wextra',
                '-Werror',
                '-I',
                str(SOURCE),
                str(c),
                str(SOURCE / 'fuota_header.c'),
                '-o',
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


if __name__ == '__main__':
    test_service_verifier()
