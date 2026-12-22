/*
 * fuzz.h - what each fuzz target gives: libFuzzer's entry point, and seeds
 * for the runner in run.c, which needs no clang.
 *
 * Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
 * SPDX-License-Identifier: GPL-2.0-only
 */
#ifndef FUZZ_H
#define FUZZ_H
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

/* Seed I into Out (at most Cap bytes); its length, 0 past the last one. */
size_t FuzzSeed(unsigned i, uint8_t *out, size_t cap);

#define FUZZ_CHECK(c) do { if (!(c)) { fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #c); abort(); } } while (0)
#endif
