/*
 * QR Code generator library (C)
 *
 * Copyright (c) Project Nayuki. (MIT License)
 * https://www.nayuki.io/page/qr-code-generator-library
 *
 * Permission is hereby granted, free of charge, to any person obtaining a copy of
 * this software and associated documentation files (the "Software"), to deal in
 * the Software without restriction, including without limitation the rights to use,
 * copy, modify, merge, publish, distribute, sublicense, and/or sell copies of the
 * Software, and to permit persons to whom the Software is furnished to do so,
 * subject to the following conditions:
 * - The above copyright notice and this permission notice shall be included in
 *   all copies or substantial portions of the Software.
 * - The Software is provided "as is", without warranty of any kind, express or
 *   implied, including but not limited to the warranties of merchantability,
 *   fitness for a particular purpose and noninfringement. In no event shall the
 *   authors or copyright holders be liable for any claim, damages or other
 *   liability, whether in an action of contract, tort or otherwise, arising from,
 *   out of or in connection with the Software or the use or other dealings in
 *   the Software.
 *
 * Version: v1.8.0 (adapted from Nayuki's canonical C source)
 * SHA-256 (qrcodegen.h): e5ba435e1fa260ff6087eeff50160375bb5d0edaefa847cc02d6fefba363f3a9
 * SHA-256 (qrcodegen.c): 86b8f6fd3b23d198d520c00fb504310dbed082bdbfa470423a8e46bb86a661b3
 */

#ifndef QRCODEGEN_H
#define QRCODEGEN_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif


/*---- Enumeration types ----*/

/* The error correction level in a QR Code symbol. */
enum qrcodegen_Ecc {
	qrcodegen_Ecc_LOW      = 0,   /* The QR Code can tolerate about  7% erroneous codewords */
	qrcodegen_Ecc_MEDIUM   = 1,   /* The QR Code can tolerate about 15% erroneous codewords */
	qrcodegen_Ecc_QUARTILE = 2,   /* The QR Code can tolerate about 25% erroneous codewords */
	qrcodegen_Ecc_HIGH     = 3,   /* The QR Code can tolerate about 30% erroneous codewords */
};

/* The mask pattern used in a QR Code symbol. */
enum qrcodegen_Mask {
	qrcodegen_Mask_AUTO = -1,  /* A special value to tell the encoder to automatically choose an appropriate mask pattern */
	qrcodegen_Mask_0    =  0,  /* The explicit mask patterns from 000 to 111 */
	qrcodegen_Mask_1    =  1,
	qrcodegen_Mask_2    =  2,
	qrcodegen_Mask_3    =  3,
	qrcodegen_Mask_4    =  4,
	qrcodegen_Mask_5    =  5,
	qrcodegen_Mask_6    =  6,
	qrcodegen_Mask_7    =  7,
};


/*---- Macro constants and functions ----*/

#define qrcodegen_VERSION_MIN   1  /* The minimum version number supported in the QR Code Model 2 standard */
#define qrcodegen_VERSION_MAX  40  /* The maximum version number supported in the QR Code Model 2 standard */

/* Calculates the number of bytes needed to store any QR Code up to and including the given version number,
 * as a compile-time constant. For example, 'uint8_t buffer[qrcodegen_BUFFER_LEN_FOR_VERSION(25)];'
 * can store any single QR Code from version 1 to 25 (inclusive). The result fits in an int (or int16_t). */
#define qrcodegen_BUFFER_LEN_FOR_VERSION(n)  ((((n)*4+17)*((n)*4+17)+7)/8+1)

/* The worst-case number of bytes needed to store one QR Code, up to and including version 40.
 * This value equals 3918, which is just under 4 kilobytes. */
#define qrcodegen_BUFFER_LEN_MAX  qrcodegen_BUFFER_LEN_FOR_VERSION(qrcodegen_VERSION_MAX)


/*---- Functions (high level) to generate QR Codes ----*/

/* Encodes the given text string to a QR Code, returning true if encoding succeeded.
 * If the data is too long to fit in any version in the given range
 * at the given ECC level, then false is returned.
 * - The input text must be encoded in UTF-8 or ASCII.
 * - The variables ecl and mask must correspond to enum constant values.
 * - Requires 1 <= minVersion <= maxVersion <= 40.
 * - The arrays tempBuffer and qrcode must each have a length
 *   of at least qrcodegen_BUFFER_LEN_FOR_VERSION(maxVersion).
 * - After the function returns, tempBuffer contains no useful data.
 * - If successful, the resulting QR Code may use numeric,
 *   alphanumeric, or byte mode to encode the text.
 * - In the most optimistic case, a QR Code at version 40 with low ECC
 *   can hold any UTF-8 string up to 2953 bytes, or any alphanumeric string
 *   up to 4296 characters, or any digit string up to 7089 characters.
 *   This is the same as qrcodegen_encodeBinary() with certain inputs. */
bool qrcodegen_encodeText(const char *text, uint8_t tempBuffer[], uint8_t qrcode[],
	enum qrcodegen_Ecc ecl, int minVersion, int maxVersion, enum qrcodegen_Mask mask, bool boostEcl);

/* Encodes the given binary data to a QR Code, returning true if encoding succeeded.
 * If the data is too long to fit in any version in the given range
 * at the given ECC level, then false is returned.
 * - The input array range dataAndTemp[0 : dataLen] should normally be
 *   valid UTF-8 text, but is not required by the QR Code standard.
 * - The variables ecl and mask must correspond to enum constant values.
 * - Requires 1 <= minVersion <= maxVersion <= 40.
 * - The arrays dataAndTemp and qrcode must each have a length
 *   of at least qrcodegen_BUFFER_LEN_FOR_VERSION(maxVersion).
 * - After the function returns, the contents of dataAndTemp may have changed,
 *   and the function has finished working when this array contains
 *   the final QR Code data.
 * - If successful, the resulting QR Code will use byte mode to encode the data.
 * - In the most optimistic case, a QR Code at version 40 with low ECC can hold any byte
 *   sequence up to length 2953. This is the same as qrcodegen_encodeText() with certain inputs. */
bool qrcodegen_encodeBinary(uint8_t dataAndTemp[], size_t dataLen, uint8_t qrcode[],
	enum qrcodegen_Ecc ecl, int minVersion, int maxVersion, enum qrcodegen_Mask mask, bool boostEcl);


/*---- Functions (low level) to generate QR Codes ----*/

/* A segment of user/application data that a QR Code symbol can convey. */
struct qrcodegen_Segment {
	/* The mode indicator of this segment. */
	enum qrcodegen_Mode {
		qrcodegen_Mode_NUMERIC      = 0x1,
		qrcodegen_Mode_ALPHANUMERIC = 0x2,
		qrcodegen_Mode_BYTE         = 0x4,
		qrcodegen_Mode_KANJI        = 0x8,
		qrcodegen_Mode_ECI          = 0x7,
	} mode;
	/* The length of this segment's unencoded data. Measured in characters for
	 * numeric/alphanumeric/kanji mode, bytes for byte mode, and 0 for ECI mode. */
	int numChars;
	/* The data bits of this segment, packed in bitwise big-endian.
	 * Can be null if the bit length is zero. */
	uint8_t *data;
	/* The number of valid data bits used in the buffer. Requires
	 * 0 <= bitLength <= 32767, and bitLength <= (capacity of data array) * 8.
	 * The character count (numChars) must agree with the segment's mode and bitLength. */
	int bitLength;
};

/* Renders a QR Code representing the given segments at the given error correction level.
 * The smallest possible QR Code version within the given range is automatically
 * chosen for the output. Iff boostEcl is true, then the ECC level of the result
 * may be higher than the ecl argument if it can be done without increasing the version.
 * The ECC level of the result is unaffected by the mask argument (because some mask has better
 * error correction than the specified ecl, but the module count is different for each ecl).
 * This function allows the user to create a custom sequence of segments that switches
 * between modes (such as alphanumeric and byte) to encode text in less space.
 * This is a low-level API; the high-level API is qrcodegen_encodeText() and qrcodegen_encodeBinary().
 * To save memory, the segments' data buffers can alias with tempBuffer,
 * and will result in them being clobbered. But the qrcode array must not alias.
 * Requires 1 <= minVersion <= maxVersion <= 40.
 * The arrays tempBuffer and qrcode must each have a length
 * of at least qrcodegen_BUFFER_LEN_FOR_VERSION(maxVersion).
 * Returns true if QR Code creation succeeded, or false if the data is too long to fit in any
 * version in the given range at the given ECC level. */
bool qrcodegen_encodeSegments(const struct qrcodegen_Segment segs[], size_t len,
	enum qrcodegen_Ecc ecl, int minVersion, int maxVersion, int mask, bool boostEcl,
	uint8_t tempBuffer[], uint8_t qrcode[]);


/* Returns the side length of the given QR Code, assuming that encoding succeeded.
 * The result is in the range [21, 177]. Note that the length of the array buffer
 * is related to the side length - every 'uint8_t qrcode[]' must have length at least
 * qrcodegen_BUFFER_LEN_FOR_VERSION(n), which equals ceil(n^2 / 8 + 1). */
int qrcodegen_getSize(const uint8_t qrcode[]);

/* Returns the color of the module (pixel) at the given coordinates of the given QR Code.
 * The top-left corner is the origin point (0, 0), with right being the positive x direction
 * and down being the positive y direction. Returns false for white and true for black.
 * If the given coordinates are out of bounds, then false (white) is returned. */
bool qrcodegen_getModule(const uint8_t qrcode[], int x, int y);

/* Appends the given number of low-order bits of the given value
 * to the given byte-oriented bit buffer, increasing the bit length.
 * Requires 0 <= numBits <= 16 and val < 2^numBits. */
void qrcodegen_appendBitsToBuffer(unsigned int val, int numBits, uint8_t buffer[], int *bitLen);

/* Adds ECC bytes and interleaves data and ECC for each block in the given QR Code symbol. */
void qrcodegen_addEccAndInterleave(uint8_t data[], int version, enum qrcodegen_Ecc ecl,
	uint8_t result[]);

/* Returns the number of data bits that can be stored in a QR Code of the given version number,
 * after all function modules are excluded. */
int qrcodegen_getNumDataCodewords(int version, enum qrcodegen_Ecc ecl);

/* Returns the number of 8-bit codewords (i.e. bytes) needed for one QR Code
 * of the given version number and error correction level, with remainder bits discarded.
 * This stateless pure function could be implemented as a (40*4)-cell lookup table. */
int qrcodegen_getNumRawDataModules(int version);

/* Returns true if and only if the i'th bit of x is 1. */
static inline bool qrcodegen_getBit(int x, int i) {
	return ((x >> i) & 1) != 0;
}

/* Makes a segment representing the given binary data encoded in byte mode.
 * All input byte arrays are acceptable. Any text string can be converted to
 * UTF-8 bytes and encoded as a byte-mode segment.
 * - The resulting segment's data/bytes/bitLength fields are set to the given
 *   data array, n*8, and n*8, respectively.
 * - The data array must not be null, and the input must have a length of at least 1. */
struct qrcodegen_Segment qrcodegen_makeBytes(const uint8_t data[], size_t len, uint8_t buf[]);

/* Makes a segment representing the given string of decimal digits encoded in numeric mode.
 * The characters allowed are: 0 to 9. */
struct qrcodegen_Segment qrcodegen_makeNumeric(const char *digits, uint8_t buf[]);

/* Makes a segment representing the given text string encoded in alphanumeric mode.
 * The characters allowed are: 0 to 9, A to Z (uppercase only), space,
 * dollar, percent, asterisk, plus, hyphen, period, slash, colon. */
struct qrcodegen_Segment qrcodegen_makeAlphanumeric(const char *text, uint8_t buf[]);

/* Tests whether the given string can be encoded as a segment in alphanumeric mode.
 * A string is encodable iff each character is in the following set: 0 to 9, A to Z
 * (uppercase only), space, dollar, percent, asterisk, plus, hyphen, period, slash, colon. */
bool qrcodegen_isAlphanumeric(const char *text);

/* Tests whether the given string can be encoded as a segment in numeric mode.
 * A string is encodable iff each character is a decimal digit (0 to 9). */
bool qrcodegen_isNumeric(const char *text);


#ifdef __cplusplus
}
#endif

#endif /* QRCODEGEN_H */
