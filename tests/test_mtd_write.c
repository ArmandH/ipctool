// Host-only simulation. No device descriptors or Linux headers required.
#include <assert.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>

enum { BLOCK = 65536, CAP = 4 * BLOCK, MEMGETINFO = 1, MTD_NORFLASH = 3 };
struct mtd_info_user {
    unsigned type, size, erasesize;
};
static struct mtd_info_user info;
static unsigned char flash[CAP], before[CAP];
static char payload[CAP];
static int erases, writes, verifies, closes, reads, passed;
static int fail_erase, fail_write, fail_verify, active_offset;
static bool fail_info, short_read;

static int mtd_open(int mtd) {
    assert(mtd == 1);
    return 99;
}

static int mock_close(int fd) {
    assert(fd == 99);
    closes++;
    return 0;
}

static int mock_ioctl(int fd, int request, struct mtd_info_user *out) {
    assert(fd == 99 && request == MEMGETINFO);
    *out = info;
    if (fail_info)
        errno = EIO;
    return fail_info ? -1 : 0;
}

static ssize_t mock_pread(int fd, char *out, size_t n, size_t off) {
    assert(fd == 99 && !erases && off <= CAP && n <= CAP - off);
    reads++;
    memcpy(out, flash + off, n);
    return (ssize_t)n - short_read;
}

static int mtd_erase_block(int fd, int off, int n) {
    assert(fd == 99 && off >= 0 && n > 0 && off % n == 0);
    assert((unsigned)n == info.erasesize && off <= CAP - n);
    assert(erases == writes && writes == verifies);
    active_offset = off;
    if (++erases == fail_erase)
        return -1;
    memset(flash + off, 0xff, n);
    return 0;
}

static bool mtd_write_block(int fd, int off, const char *data, size_t n) {
    assert(fd == 99 && off >= 0 && off <= CAP && n <= (size_t)(CAP - off));
    assert(n == info.erasesize && off == active_offset && erases == writes + 1);
    if (++writes == fail_write)
        return false;
    for (size_t i = 0; i < n; i++)
        flash[off + i] &= (unsigned char)data[i];
    return true;
}

static bool mtd_verify_block(int mtd, int fd, int off, const char *data,
                             size_t n) {
    assert(mtd == 1 && fd == 99 && off >= 0 && off <= CAP);
    assert(n <= (size_t)(CAP - off) && n == info.erasesize);
    assert(off == active_offset && writes == verifies + 1);
    verifies++;
    return verifies != fail_verify && !memcmp(flash + off, data, n);
}

#define ioctl mock_ioctl
#define close mock_close
#define pread mock_pread
#include "mtd_write_under_test.h"

static void reset(void) {
    info = (struct mtd_info_user){MTD_NORFLASH, CAP, BLOCK};
    erases = writes = verifies = closes = reads = fail_erase = 0;
    fail_info = short_read = false;
    fail_write = fail_verify = 0;
    for (int i = 0; i < CAP; ++i)
        before[i] = flash[i] = (unsigned char)(i % 127);
    memset(payload, 0xa5, BLOCK);
    memset(payload + BLOCK, 0xdb, BLOCK);
    memset(payload + 2 * BLOCK, 0xe7, 2 * BLOCK);
}

static void success(unsigned off, size_t n, int blocks) {
    assert(n <= sizeof(payload));
    assert(mtd_write(1, off, info.erasesize, payload, n));
    assert(closes == 1 && erases == blocks && writes == blocks && verifies == blocks);
    memcpy(before + off, payload, n);
    assert(!memcmp(before, flash, CAP));
}

static void reject(unsigned off, unsigned block, size_t n) {
    assert(!mtd_write(1, off, block, payload, n));
    assert(closes == 1 && !erases && !writes && !memcmp(before, flash, CAP));
}

static void pass(const char *name) {
    printf("PASS %02d  %s\n", ++passed, name);
    reset();
}

int main(void) {
    reset();
    success(0, BLOCK, 1);
    pass("single block");

    success(0, 2 * BLOCK, 2);
    pass("128 KiB environment across two blocks");

    reject(0, BLOCK / 2, BLOCK);
    pass("wrong erase geometry");

    reject(1, BLOCK, BLOCK);
    pass("unaligned start");

    info.type = 4;
    reject(0, BLOCK, BLOCK - 1);
    pass("partial non-NOR write rejected");

    reject(3 * BLOCK, BLOCK, 2 * BLOCK);
    pass("partition overflow");

    fail_erase = 1;
    assert(!mtd_write(1, 0, BLOCK, payload, BLOCK));
    assert(erases == 1 && !writes && closes == 1);
    pass("first erase failure");

    fail_write = 1;
    assert(!mtd_write(1, 0, BLOCK, payload, BLOCK));
    assert(writes == 1 && !verifies && closes == 1);
    pass("write failure");

    fail_verify = 1;
    assert(!mtd_write(1, 0, BLOCK, payload, BLOCK));
    assert(verifies == 1 && closes == 1);
    pass("verification failure");

    reject(0, 0, BLOCK);
    pass("zero erase size");

    reject(0, BLOCK, 0);
    pass("zero length");

    fail_info = true;
    reject(0, BLOCK, BLOCK);
    pass("geometry query failure");

    fail_erase = 2;
    assert(!mtd_write(1, 0, BLOCK, payload, 2 * BLOCK));
    assert(erases == 2 && writes == 1 && verifies == 1 && closes == 1);
    assert(!memcmp(flash, payload, BLOCK));
    assert(!memcmp(flash + BLOCK, before + BLOCK, CAP - BLOCK));
    pass("second erase failure stops programming");

    success(BLOCK, BLOCK, 1);
    pass("nonzero offset");

    success(2 * BLOCK, 2 * BLOCK, 2);
    pass("exact partition end");

    info.erasesize = 2 * BLOCK;
    success(2 * BLOCK, BLOCK, 1);
    assert(reads == 1 && verifies == 1);
    reset();
    success(BLOCK, BLOCK + 17, 2);
    assert(reads == 1 && verifies == 2);
    reset();
    short_read = true;
    reject(0, BLOCK, BLOCK + 17);
    reset();
    info.size = BLOCK + 17;
    reject(0, BLOCK, BLOCK + 17);
    pass("NOR suffix preserved, short reads and truncated blocks rejected");

    fail_write = 1;
    assert(!mtd_write(1, 0, BLOCK, payload, 3 * BLOCK));
    assert(erases == 1 && writes == 1 && !verifies && closes == 1);
    assert(!memcmp(flash + BLOCK, before + BLOCK, CAP - BLOCK));
    pass("first write failure leaves later blocks intact");

    fail_write = 2;
    assert(!mtd_write(1, 0, BLOCK, payload, 3 * BLOCK));
    assert(erases == 2 && writes == 2 && verifies == 1 && closes == 1);
    assert(!memcmp(flash, payload, BLOCK));
    assert(!memcmp(flash + 2 * BLOCK, before + 2 * BLOCK, 2 * BLOCK));
    pass("second write failure preserves verified prefix and untouched suffix");

    fail_verify = 2;
    assert(!mtd_write(1, 0, BLOCK, payload, 3 * BLOCK));
    assert(erases == 2 && writes == 2 && verifies == 2 && closes == 1);
    assert(!memcmp(flash, payload, BLOCK));
    assert(!memcmp(flash + 2 * BLOCK, before + 2 * BLOCK, 2 * BLOCK));
    pass("intermediate verify failure stops before third erase");

    fail_verify = 1;
    assert(!mtd_write(1, BLOCK, BLOCK, payload, BLOCK + 17));
    assert(reads == 1 && erases == 1 && writes == 1 && verifies == 1);
    assert(closes == 1 && !memcmp(flash, before, BLOCK));
    assert(!memcmp(flash + 2 * BLOCK, before + 2 * BLOCK, 2 * BLOCK));
    reset();
    fail_write = 2;
    assert(!mtd_write(1, BLOCK, BLOCK, payload, BLOCK + 17));
    assert(reads == 1 && erases == 2 && writes == 2 && verifies == 1);
    assert(closes == 1 && !memcmp(flash, before, BLOCK));
    assert(!memcmp(flash + BLOCK, payload, BLOCK));
    assert(!memcmp(flash + 3 * BLOCK, before + 3 * BLOCK, BLOCK));
    pass("failure before and during the partial NOR block");

    assert(passed == 20);
    puts("ALL 20 TESTS PASSED");
    return 0;
}
