#pragma once
/* Minimal assert.h for qrcodegen in a libc-free build.
 *
 * A no-op would turn a violated precondition (e.g. an undersized buffer or
 * out-of-range version) into silent undefined behaviour -- potentially an
 * out-of-bounds write. We have no libc abort(), so trap instead: this faults
 * the component cleanly (caught by core) rather than corrupting memory. */
#define assert(cond) do { if (!(cond)) __builtin_trap(); } while (0)
