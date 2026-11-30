/* SPDX-License-Identifier: MPL-2.0 */
#ifndef GP_COMPOSITE_BENCH_WIRE_H
#define GP_COMPOSITE_BENCH_WIRE_H

/* USB-only diagnostic, not a GamePad command or a control lease. */
#define GP_COMPOSITE_BENCH_QUERY 0x30u
#define GP_COMPOSITE_BENCH_REPLY 0x31u
#define GP_COMPOSITE_BENCH_SIZE 8u
#define GP_COMPOSITE_BENCH_SIGNATURE 0x31425547u
#endif
