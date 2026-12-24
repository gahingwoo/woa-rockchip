/*
 * sha256range.exe - the SHA-256 of a range of a disk or a file
 *
 *   sha256range PATH OFFSET LENGTH [SHA256]
 *
 * PATH is a file or a whole disk (\\.\PhysicalDrive0). OFFSET and LENGTH are
 * decimal byte counts, multiples of the sector size (512 on eMMC).
 *
 * Every byte of the range is read, past the system's cache. One line goes to
 * stdout:
 *
 *   sha256=<64 hex digits> bytes=<LENGTH> empty=<0|1> seconds=<n>
 *
 * empty=1: the range holds only zeros. What went wrong goes to stdout too, so
 * that it is in the caller's log; stderr has the progress and the usage.
 *
 * Exit code: 0 the SHA-256 is the one given (or none was given), 1 it is
 * another one, 2 the range could not be read or the arguments are wrong.
 *
 * Maskrom Studio's staged install runs it in WinPE, from woa-tools on the
 * media, for the Armbian partition and Armbian's U-Boot, which the PC cannot
 * read back over MaskROM. The file's presence is how it knows that this WinPE
 * can do the check: do not rename it, and keep the arguments and exit codes.
 *
 * Opens for reading only.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */

#include <windows.h>
#include <bcrypt.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHUNK (4u << 20)

enum { SAME = 0, DIFFERENT = 1, UNREADABLE = 2 };

static int ParseBytes(const wchar_t *s, unsigned long long *out)
{
    wchar_t *end = NULL;

    if (s[0] < L'0' || s[0] > L'9') {
        return 0;
    }
    errno = 0;
    *out = wcstoull(s, &end, 10);
    return errno == 0 && *end == L'\0' && *out <= MAXLONGLONG;
}

/* 64 hex digits in either case, as lower case. */
static int ParseSha(const wchar_t *s, char out[65])
{
    int i;

    for (i = 0; i < 64; i++) {
        wchar_t c = s[i];

        if (c >= L'A' && c <= L'F') {
            c = (wchar_t)(c - L'A' + L'a');
        }
        if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) {
            return 0;
        }
        out[i] = (char)c;
    }
    out[64] = '\0';
    return s[64] == L'\0';
}

static int OnlyZeros(const unsigned char *b, DWORD n)
{
    return b[0] == 0 && memcmp(b, b + 1, n - 1) == 0;
}

/* The range, whole; 0 with a message when any of it cannot be read. */
static int HashRange(HANDLE file, BCRYPT_HASH_HANDLE hash, unsigned char *buf,
                     unsigned long long offset, unsigned long long length, int *empty)
{
    unsigned long long done = 0;
    unsigned int shown = 101;
    LARGE_INTEGER at;

    at.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(file, at, NULL, FILE_BEGIN)) {
        printf("cannot go to byte %llu (error %lu)\n", offset, GetLastError());
        return 0;
    }
    *empty = 1;
    while (done < length) {
        DWORD want = length - done < CHUNK ? (DWORD)(length - done) : CHUNK;
        DWORD got = 0;
        unsigned int percent = (unsigned int)(done * 100 / length);
        NTSTATUS st;

        if (percent != shown) {
            fprintf(stderr, "\r%u%% ", percent);
            shown = percent;
        }
        if (!ReadFile(file, buf, want, &got, NULL)) {
            printf("cannot read %lu bytes at %llu (error %lu)\n", want, offset + done, GetLastError());
            return 0;
        }
        if (got != want) {
            printf("only %lu of %lu bytes at %llu: the range goes past the end\n", got, want, offset + done);
            return 0;
        }
        if (*empty && !OnlyZeros(buf, got)) {
            *empty = 0;
        }
        st = BCryptHashData(hash, buf, got, 0);
        if (!BCRYPT_SUCCESS(st)) {
            printf("BCryptHashData failed (0x%08lx)\n", (unsigned long)st);
            return 0;
        }
        done += got;
    }
    fprintf(stderr, "\r100%%\n");
    return 1;
}

int wmain(int argc, wchar_t **argv)
{
    unsigned long long offset, length, began;
    char want[65] = "", sha[65];
    unsigned char digest[32];
    unsigned char *buf;
    HANDLE file;
    BCRYPT_ALG_HANDLE alg = NULL;
    BCRYPT_HASH_HANDLE hash = NULL;
    int empty = 0, i;

    if (argc < 4 || argc > 5 || !ParseBytes(argv[2], &offset) || !ParseBytes(argv[3], &length) || length == 0 ||
        offset % 512 || length % 512 || offset > MAXLONGLONG - length || (argc == 5 && !ParseSha(argv[4], want))) {
        fprintf(stderr, "sha256range PATH OFFSET LENGTH [SHA256]\n"
                        "OFFSET and LENGTH in bytes, multiples of 512\n");
        return UNREADABLE;
    }
    /* No cache: what is hashed comes from the disk. */
    file = CreateFileW(argv[1], GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING,
                       FILE_FLAG_NO_BUFFERING | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        printf("cannot open %ls (error %lu)\n", argv[1], GetLastError());
        return UNREADABLE;
    }
    buf = VirtualAlloc(NULL, CHUNK, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!buf || !BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, NULL, 0)) ||
        !BCRYPT_SUCCESS(BCryptCreateHash(alg, &hash, NULL, 0, NULL, 0, 0))) {
        printf("cannot set up SHA-256\n");
        return UNREADABLE;
    }
    began = GetTickCount64();
    if (!HashRange(file, hash, buf, offset, length, &empty)) {
        return UNREADABLE;
    }
    if (!BCRYPT_SUCCESS(BCryptFinishHash(hash, digest, sizeof(digest), 0))) {
        printf("cannot finish the SHA-256\n");
        return UNREADABLE;
    }
    for (i = 0; i < 32; i++) {
        sprintf(sha + 2 * i, "%02x", digest[i]);
    }
    printf("sha256=%s bytes=%llu empty=%d seconds=%llu\n", sha, length, empty, (GetTickCount64() - began + 500) / 1000);
    BCryptDestroyHash(hash);
    BCryptCloseAlgorithmProvider(alg, 0);
    CloseHandle(file);
    return argc == 5 && strcmp(sha, want) != 0 ? DIFFERENT : SAME;
}
