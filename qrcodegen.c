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

#include "qrcodegen.h"
#include <assert.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>


/*---- Tables of constants ----*/

/* ECC codewords per block for versions 1..40, ECLs LOW=0..HIGH=3.
   Index 0 of each row is a sentinel (-1). */
static const int8_t ECC_CODEWORDS_PER_BLOCK[4][41] = {
	/* Version: 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40 */
	{-1, 7,10,15,20,26,18,20,24,30,18,20,24,26,30,22,24,28,30,28,28,28,28,30,30,26,28,30,30,30,30,30,30,30,30,30,30,30,30,30,30},  /* ECL_LOW      */
	{-1,10,16,26,18,24,16,18,22,22,26,30,22,22,24,24,28,28,26,26,26,26,28,28,28,28,28,28,28,28,28,28,28,28,28,28,28,28,28,28,28},  /* ECL_MEDIUM   */
	{-1,13,22,18,26,18,24,18,22,20,24,28,26,24,20,30,24,28,28,26,30,28,30,30,30,30,28,30,30,30,30,30,30,30,30,30,30,30,30,30,30},  /* ECL_QUARTILE */
	{-1,17,28,22,16,22,28,26,26,24,28,24,28,22,24,24,30,28,28,26,28,30,24,30,30,30,30,30,30,30,30,30,30,30,30,30,30,30,30,30,30},  /* ECL_HIGH     */
};

/* Number of error-correction blocks for versions 1..40, ECLs LOW=0..HIGH=3.
   Index 0 of each row is a sentinel (-1). */
static const int8_t NUM_ERROR_CORRECTION_BLOCKS[4][41] = {
	/* Version: 0,  1,  2,  3,  4,  5,  6,  7,  8,  9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32, 33, 34, 35, 36, 37, 38, 39, 40 */
	{-1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4, 4, 4, 4, 4, 6, 6, 6, 6, 7, 8, 8, 9, 9,10,12,12,12,13,14,15,16,17,18,19,19,20,21,22,24,25},  /* ECL_LOW      */
	{-1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9,10,10,11,13,14,16,17,17,18,20,21,23,25,26,28,29,31,33,35,37,38,40,43,45,47,49},  /* ECL_MEDIUM   */
	{-1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8, 8,10,12,16,12,17,16,18,21,20,23,23,25,27,29,34,34,35,38,40,43,45,48,51,53,56,59,62,65,68},  /* ECL_QUARTILE */
	{-1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8,11,11,16,16,18,16,19,21,25,25,25,34,30,32,35,37,40,42,45,48,51,54,57,60,63,66,70,74,77,81},  /* ECL_HIGH     */
};


/*---- Private function prototypes ----*/

static int  getNumDataCodewords(int version, enum qrcodegen_Ecc ecl);
static int  getNumRawDataModules(int version);
static void addEccAndInterleave(uint8_t data[], int version, enum qrcodegen_Ecc ecl, uint8_t result[]);
static void reedSolomonComputeDivisor(int degree, uint8_t result[]);
static void reedSolomonComputeRemainder(const uint8_t data[], int dataLen,
	const uint8_t generator[], int degree, uint8_t result[]);
static uint8_t reedSolomonMultiply(uint8_t x, uint8_t y);
static void initializeFunctionModules(int version, uint8_t qrcode[]);
static void drawLightFunctionModules(uint8_t qrcode[], int version);
static void drawFormatBits(enum qrcodegen_Ecc ecl, int mask, uint8_t qrcode[]);
static void drawVersion(uint8_t qrcode[], int version);
static void drawTimingPatterns(uint8_t qrcode[]);
static void drawFinderPattern(uint8_t qrcode[], int x, int y);
static void drawAlignmentPattern(uint8_t qrcode[], int x, int y);
static int  getAlignmentPatternPositions(int version, uint8_t result[7]);
static void fillRectangle(int left, int top, int width, int height, uint8_t qrcode[]);
static void drawCodewords(const uint8_t data[], int dataLen, uint8_t qrcode[]);
static void applyMask(const uint8_t functionModules[], uint8_t qrcode[], int mask);
static long getPenaltyScore(const uint8_t qrcode[]);
static void setModule(uint8_t qrcode[], int x, int y, bool isDark);
static bool getModuleUnmasked(const uint8_t qrcode[], int x, int y);


/*---- High-level QR Code encoding functions ----*/

bool qrcodegen_encodeText(const char *text, uint8_t tempBuffer[], uint8_t qrcode[],
		enum qrcodegen_Ecc ecl, int minVersion, int maxVersion,
		enum qrcodegen_Mask mask, bool boostEcl) {
	size_t textLen = strlen(text);
	if (textLen == 0)
		return qrcodegen_encodeSegments(NULL, 0, ecl, minVersion, maxVersion,
		                                mask, boostEcl, tempBuffer, qrcode);
	struct qrcodegen_Segment seg;
	if (qrcodegen_isNumeric(text))
		seg = qrcodegen_makeNumeric(text, tempBuffer);
	else if (qrcodegen_isAlphanumeric(text))
		seg = qrcodegen_makeAlphanumeric(text, tempBuffer);
	else {
		seg.mode      = qrcodegen_Mode_BYTE;
		seg.numChars  = (int)textLen;
		seg.bitLength = (int)(textLen * 8);
		memcpy(tempBuffer, text, textLen);
		seg.data = tempBuffer;
	}
	return qrcodegen_encodeSegments(&seg, 1, ecl, minVersion, maxVersion,
	                                mask, boostEcl, tempBuffer, qrcode);
}


bool qrcodegen_encodeBinary(uint8_t dataAndTemp[], size_t dataLen, uint8_t qrcode[],
		enum qrcodegen_Ecc ecl, int minVersion, int maxVersion,
		enum qrcodegen_Mask mask, bool boostEcl) {
	struct qrcodegen_Segment seg;
	seg.mode      = qrcodegen_Mode_BYTE;
	seg.numChars  = (int)dataLen;
	seg.bitLength = (int)(dataLen * 8);
	seg.data      = dataAndTemp;
	return qrcodegen_encodeSegments(&seg, 1, ecl, minVersion, maxVersion,
	                                mask, boostEcl, dataAndTemp, qrcode);
}


/*---- Low-level QR Code encoding functions ----*/

bool qrcodegen_encodeSegments(const struct qrcodegen_Segment segs[], size_t len,
		enum qrcodegen_Ecc ecl, int minVersion, int maxVersion,
		int mask, bool boostEcl,
		uint8_t tempBuffer[], uint8_t qrcode[]) {
	assert(qrcodegen_VERSION_MIN <= minVersion
	       && minVersion <= maxVersion
	       && maxVersion <= qrcodegen_VERSION_MAX);
	assert(0 <= (int)ecl && (int)ecl <= 3 && -1 <= mask && mask <= 7);

	/* Find the minimal version that fits the data */
	int version, dataUsedBits;
	for (version = minVersion; ; version++) {
		int dataCapacityBits = getNumDataCodewords(version, ecl) * 8;
		dataUsedBits = 0;
		for (size_t i = 0; i < len; i++) {
			assert(segs[i].numChars >= 0 && segs[i].bitLength >= 0);
			int ccbits;
			switch (segs[i].mode) {
				case qrcodegen_Mode_NUMERIC:
					ccbits = (version <= 9) ? 10 : (version <= 26) ? 12 : 14;
					break;
				case qrcodegen_Mode_ALPHANUMERIC:
					ccbits = (version <= 9) ? 9 : (version <= 26) ? 11 : 13;
					break;
				case qrcodegen_Mode_BYTE:
					ccbits = (version <= 9) ? 8 : 16;
					break;
				case qrcodegen_Mode_KANJI:
					ccbits = (version <= 9) ? 8 : (version <= 26) ? 10 : 12;
					break;
				default: /* ECI */
					ccbits = 0;
					break;
			}
			dataUsedBits += 4 + ccbits + segs[i].bitLength;
			if (dataUsedBits > dataCapacityBits) {
				dataUsedBits = INT_MAX;
				break;
			}
		}
		if (dataUsedBits <= dataCapacityBits)
			break;
		if (version >= maxVersion) {
			qrcode[0] = 0;
			return false;
		}
	}
	assert(dataUsedBits <= getNumDataCodewords(version, ecl) * 8);

	/* Boost ECC level if it fits */
	for (int i = (int)qrcodegen_Ecc_MEDIUM; i <= (int)qrcodegen_Ecc_HIGH && boostEcl; i++) {
		if (dataUsedBits <= getNumDataCodewords(version, (enum qrcodegen_Ecc)i) * 8)
			ecl = (enum qrcodegen_Ecc)i;
	}

	/* Assemble data codewords into qrcode[] used as a plain bit buffer here.
	 * Crucially this is SEPARATE from tempBuffer (= seg.data for encodeBinary),
	 * so the original input bytes are not aliased or overwritten during packing. */
	int dataCapacityBits = getNumDataCodewords(version, ecl) * 8;
	memset(qrcode, 0, (size_t)qrcodegen_BUFFER_LEN_FOR_VERSION(version));
	int bitLen = 0;
	for (size_t i = 0; i < len; i++) {
		int modeVal;
		switch (segs[i].mode) {
			case qrcodegen_Mode_NUMERIC:      modeVal = 0x1; break;
			case qrcodegen_Mode_ALPHANUMERIC: modeVal = 0x2; break;
			case qrcodegen_Mode_BYTE:         modeVal = 0x4; break;
			case qrcodegen_Mode_KANJI:        modeVal = 0x8; break;
			default:                          modeVal = 0x7; break;
		}
		qrcodegen_appendBitsToBuffer((unsigned)modeVal, 4, qrcode, &bitLen);
		int ccbits;
		switch (segs[i].mode) {
			case qrcodegen_Mode_NUMERIC:
				ccbits = (version <= 9) ? 10 : (version <= 26) ? 12 : 14; break;
			case qrcodegen_Mode_ALPHANUMERIC:
				ccbits = (version <= 9) ? 9 : (version <= 26) ? 11 : 13; break;
			case qrcodegen_Mode_BYTE:
				ccbits = (version <= 9) ? 8 : 16; break;
			case qrcodegen_Mode_KANJI:
				ccbits = (version <= 9) ? 8 : (version <= 26) ? 10 : 12; break;
			default:
				ccbits = 0; break;
		}
		qrcodegen_appendBitsToBuffer((unsigned)segs[i].numChars, ccbits, qrcode, &bitLen);
		/* Read segment bits from seg.data (= tempBuffer/input), write into qrcode -- no alias. */
		for (int j = 0; j < segs[i].bitLength; j++, bitLen++)
			if (((segs[i].data[j >> 3] >> (7 - (j & 7))) & 1) != 0)
				qrcode[bitLen >> 3] |= (uint8_t)(1 << (7 - (bitLen & 7)));
	}
	assert(bitLen <= dataCapacityBits);

	/* Terminator + byte-align + padding */
	int terminatorBits = dataCapacityBits - bitLen;
	if (terminatorBits > 4) terminatorBits = 4;
	qrcodegen_appendBitsToBuffer(0, terminatorBits, qrcode, &bitLen);
	qrcodegen_appendBitsToBuffer(0, (8 - bitLen % 8) % 8, qrcode, &bitLen);
	assert(bitLen % 8 == 0);
	for (uint8_t padByte = 0xEC; bitLen < dataCapacityBits; padByte ^= 0xEC ^ 0x11)
		qrcodegen_appendBitsToBuffer(padByte, 8, qrcode, &bitLen);

	/* ECC + interleave: reads the assembled codewords from qrcode[], writes
	 * the fully interleaved payload into tempBuffer[].  No aliasing. */
	addEccAndInterleave(qrcode, version, ecl, tempBuffer);

	/* Re-initialise qrcode as the module canvas (zeroes it, sets qrcode[0]=version). */
	initializeFunctionModules(version, qrcode);
	/* Place interleaved codeword bits into data module positions. */
	drawCodewords(tempBuffer, getNumRawDataModules(version) / 8, qrcode);
	drawLightFunctionModules(qrcode, version);
	/* Build the function-module occupancy map in tempBuffer so applyMask knows
	 * which positions must NOT be XORed.  initializeFunctionModules marks ALL function
	 * module positions as dark (true) -- we do NOT call drawLightFunctionModules here,
	 * because the occupancy map needs 1 at every function position regardless of its
	 * actual dark/light value. */
	initializeFunctionModules(version, tempBuffer);

	/* Choose best mask */
	if (mask == qrcodegen_Mask_AUTO) {
		long minPenalty = LONG_MAX;
		for (int i = 0; i < 8; i++) {
			drawFormatBits(ecl, i, qrcode);
			applyMask(tempBuffer, qrcode, i);
			long penalty = getPenaltyScore(qrcode);
			if (penalty < minPenalty) {
				mask = i;
				minPenalty = penalty;
			}
			applyMask(tempBuffer, qrcode, i);  /* undo */
		}
	}
	assert(0 <= mask && mask <= 7);
	drawFormatBits(ecl, mask, qrcode);
	applyMask(tempBuffer, qrcode, mask);
	return true;
}


/*---- ECC and interleaving ----*/

/* Adds ECC bytes to each block and interleaves into result[]. */
static void addEccAndInterleave(uint8_t data[], int version,
		enum qrcodegen_Ecc ecl, uint8_t result[]) {
	int numBlocks     = NUM_ERROR_CORRECTION_BLOCKS[(int)ecl][version];
	int blockEccLen   = ECC_CODEWORDS_PER_BLOCK[(int)ecl][version];
	int rawCodewords  = getNumRawDataModules(version) / 8;
	int dataLen       = getNumDataCodewords(version, ecl);
	int numShortBlocks = numBlocks - rawCodewords % numBlocks;
	int shortBlockDataLen = rawCodewords / numBlocks - blockEccLen;

	/* Compute generator polynomial */
	uint8_t generator[30];
	reedSolomonComputeDivisor(blockEccLen, generator);

	/* For each block: compute ECC, then copy data bytes into result interleaved */
	int datOff = 0;  /* offset into data[] for current block's data bytes */
	for (int i = 0; i < numBlocks; i++) {
		int datLen = shortBlockDataLen + (i >= numShortBlocks ? 1 : 0);
		uint8_t ecc[30];
		reedSolomonComputeRemainder(data + datOff, datLen, generator, blockEccLen, ecc);

		/* Interleave data bytes */
		for (int j = 0; j < shortBlockDataLen; j++)
			result[numBlocks * j + i] = data[datOff + j];
		if (i >= numShortBlocks)  /* long block has one extra data byte */
			result[numBlocks * shortBlockDataLen + (i - numShortBlocks)] = data[datOff + shortBlockDataLen];

		/* Interleave ECC bytes */
		for (int j = 0; j < blockEccLen; j++)
			result[dataLen + numBlocks * j + i] = ecc[j];

		datOff += datLen;
	}
}


void qrcodegen_addEccAndInterleave(uint8_t data[], int version,
		enum qrcodegen_Ecc ecl, uint8_t result[]) {
	addEccAndInterleave(data, version, ecl, result);
}


/*---- Raw data module count ----*/

static int getNumRawDataModules(int ver) {
	assert(qrcodegen_VERSION_MIN <= ver && ver <= qrcodegen_VERSION_MAX);
	int size   = ver * 4 + 17;
	int result = size * size;
	result -= 8 * 8 * 3;        /* three finders + separators */
	result -= 15 * 2 + 1;       /* format info bits + dark module */
	result -= (size - 16) * 2;  /* timing patterns (excl. finder overlap) */
	if (ver >= 2) {
		int numAlign = ver / 7 + 2;
		result -= (numAlign - 1) * (numAlign - 1) * 25;
		result -= (numAlign - 2) * 2 * 20;
	}
	if (ver >= 7)
		result -= 6 * 3 * 2;  /* version info bits */
	assert(208 <= result && result <= 29648);
	return result;
}

int qrcodegen_getNumRawDataModules(int version) {
	return getNumRawDataModules(version);
}


/*---- Data codeword count ----*/

static int getNumDataCodewords(int ver, enum qrcodegen_Ecc ecl) {
	return getNumRawDataModules(ver) / 8
	       - ECC_CODEWORDS_PER_BLOCK[(int)ecl][ver]
	       * NUM_ERROR_CORRECTION_BLOCKS[(int)ecl][ver];
}

int qrcodegen_getNumDataCodewords(int version, enum qrcodegen_Ecc ecl) {
	return getNumDataCodewords(version, ecl);
}


/*---- Reed-Solomon ECC ----*/

static void reedSolomonComputeDivisor(int degree, uint8_t result[]) {
	assert(1 <= degree && degree <= 30);
	memset(result, 0, (size_t)degree);
	result[degree - 1] = 1;

	uint8_t root = 1;
	for (int i = 0; i < degree; i++) {
		for (int j = 0; j < degree; j++) {
			result[j] = reedSolomonMultiply(result[j], root);
			if (j + 1 < degree)
				result[j] ^= result[j + 1];
		}
		root = reedSolomonMultiply(root, 0x02);
	}
}

static void reedSolomonComputeRemainder(const uint8_t data[], int dataLen,
		const uint8_t generator[], int degree, uint8_t result[]) {
	assert(1 <= degree && degree <= 30);
	memset(result, 0, (size_t)degree);
	for (int i = 0; i < dataLen; i++) {
		uint8_t factor = data[i] ^ result[0];
		memmove(&result[0], &result[1], (size_t)(degree - 1));
		result[degree - 1] = 0;
		for (int j = 0; j < degree; j++)
			result[j] ^= reedSolomonMultiply(generator[j], factor);
	}
}

/* GF(2^8) multiply, modulus 0x11D */
static uint8_t reedSolomonMultiply(uint8_t x, uint8_t y) {
	uint8_t z = 0;
	for (int i = 7; i >= 0; i--) {
		z = (uint8_t)((z << 1) ^ ((z >> 7) * 0x11D));
		z ^= (uint8_t)(((y >> i) & 1) * x);
	}
	return z;
}


/*---- Module access ----*/

int qrcodegen_getSize(const uint8_t qrcode[]) {
	assert(qrcode[0] != 0);
	return qrcode[0] * 4 + 17;
}

bool qrcodegen_getModule(const uint8_t qrcode[], int x, int y) {
	int qrsize = qrcode[0] * 4 + 17;
	if (x < 0 || x >= qrsize || y < 0 || y >= qrsize)
		return false;
	int index = y * qrsize + x;
	return qrcodegen_getBit(qrcode[index / 8 + 1], 7 - (index % 8));
}

static void setModule(uint8_t qrcode[], int x, int y, bool isDark) {
	int qrsize = qrcode[0] * 4 + 17;
	assert(0 <= x && x < qrsize && 0 <= y && y < qrsize);
	int index    = y * qrsize + x;
	int bitIndex = 7 - (index % 8);
	int byteIndex = index / 8 + 1;
	if (isDark)
		qrcode[byteIndex] |=  (uint8_t)(1 << bitIndex);
	else
		qrcode[byteIndex] &= (uint8_t)(~(1 << bitIndex));
}

/* Read module without bounds check (used internally during draw). */
static bool getModuleUnmasked(const uint8_t qrcode[], int x, int y) {
	int qrsize = qrcode[0] * 4 + 17;
	int index = y * qrsize + x;
	return qrcodegen_getBit(qrcode[index / 8 + 1], 7 - (index % 8));
}

/*---- Function-module drawing ----*/

/* fillRectangle: set all modules in the given rect to dark (used for occupancy map). */
static void fillRectangle(int left, int top, int width, int height, uint8_t qrcode[]) {
	for (int dy = 0; dy < height; dy++)
		for (int dx = 0; dx < width; dx++)
			setModule(qrcode, left + dx, top + dy, true);
}

/* Initialize function modules: blank the grid, then mark ALL function module
 * positions as dark so the occupancy map is correct for drawCodewords and applyMask. */
static void initializeFunctionModules(int version, uint8_t qrcode[]) {
	int qrsize = version * 4 + 17;
	memset(qrcode, 0, (size_t)((qrsize * qrsize + 7) / 8 + 1));
	qrcode[0] = (uint8_t)version;

	/* Finder patterns + separators (3 corners, 9x9 each including separator) */
	fillRectangle(0, 0, 9, 9, qrcode);
	fillRectangle(qrsize - 8, 0, 8, 9, qrcode);
	fillRectangle(0, qrsize - 8, 9, 8, qrcode);

	/* Timing strips (column 6 and row 6, full height/width) */
	fillRectangle(6, 0, 1, qrsize, qrcode);
	fillRectangle(0, 6, qrsize, 1, qrcode);

	/* Format info copies */
	fillRectangle(0, 8, 9, 1, qrcode);   /* top-left horizontal, row 8 cols 0-8 */
	fillRectangle(8, 0, 1, 8, qrcode);   /* top-left vertical, col 8 rows 0-7 */
	fillRectangle(qrsize - 8, 8, 8, 1, qrcode);  /* top-right copy, row 8 */
	fillRectangle(8, qrsize - 7, 1, 7, qrcode);  /* bottom-left copy, col 8 */

	/* Dark module (always-dark, adjacent to bottom-left format info) */
	setModule(qrcode, 8, qrsize - 8, true);

	/* Version info blocks (only for version >= 7) */
	if (version >= 7) {
		fillRectangle(qrsize - 11, 0, 3, 6, qrcode);
		fillRectangle(0, qrsize - 11, 6, 3, qrcode);
	}

	/* Alignment patterns (all positions, excluding ones that overlap finder corners) */
	uint8_t alignPatPos[7];
	int numAlign = getAlignmentPatternPositions(version, alignPatPos);
	for (int i = 0; i < numAlign; i++) {
		for (int j = 0; j < numAlign; j++) {
			if ((i == 0 && j == 0) || (i == 0 && j == numAlign - 1)
			        || (i == numAlign - 1 && j == 0))
				continue;  /* overlaps finder corner */
			fillRectangle(alignPatPos[i] - 2, alignPatPos[j] - 2, 5, 5, qrcode);
		}
	}
}

static void drawTimingPatterns(uint8_t qrcode[]) {
	int qrsize = qrcodegen_getSize(qrcode);
	for (int i = 7; i < qrsize - 7; i++) {
		setModule(qrcode, i, 6, i % 2 == 0);
		setModule(qrcode, 6, i, i % 2 == 0);
	}
}

/* 9x9 finder (center at x,y), including separator ring. */
static void drawFinderPattern(uint8_t qrcode[], int x, int y) {
	int qrsize = qrcodegen_getSize(qrcode);
	for (int dy = -4; dy <= 4; dy++) {
		for (int dx = -4; dx <= 4; dx++) {
			int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
			int xx = x + dx, yy = y + dy;
			if (0 <= xx && xx < qrsize && 0 <= yy && yy < qrsize)
				setModule(qrcode, xx, yy, dist != 2 && dist != 4);
		}
	}
}

/* 5x5 alignment pattern (center at x,y). */
static void drawAlignmentPattern(uint8_t qrcode[], int x, int y) {
	for (int dy = -2; dy <= 2; dy++)
		for (int dx = -2; dx <= 2; dx++) {
			int dist = abs(dx) > abs(dy) ? abs(dx) : abs(dy);
			setModule(qrcode, x + dx, y + dy, dist != 1);
		}
}

static int getAlignmentPatternPositions(int version, uint8_t result[7]) {
	if (version == 1)
		return 0;
	int numAlign = version / 7 + 2;
	int step = (version == 32) ? 26
	         : ((version * 4 + numAlign * 2 + 1) / (2 * numAlign - 2) * 2);
	result[0] = 6;
	for (int i = numAlign - 1, pos = version * 4 + 10; i >= 1; i--, pos -= step)
		result[i] = (uint8_t)pos;
	return numAlign;
}

static void drawFormatBits(enum qrcodegen_Ecc ecl, int mask, uint8_t qrcode[]) {
	int errCorrLvl;
	switch (ecl) {
		case qrcodegen_Ecc_LOW:      errCorrLvl = 1; break;
		case qrcodegen_Ecc_MEDIUM:   errCorrLvl = 0; break;
		case qrcodegen_Ecc_QUARTILE: errCorrLvl = 3; break;
		case qrcodegen_Ecc_HIGH:     errCorrLvl = 2; break;
		default:                     errCorrLvl = 0; break;
	}
	int data = errCorrLvl << 3 | mask;
	int rem  = data;
	for (int i = 0; i < 10; i++)
		rem = (rem << 1) ^ ((rem >> 9) * 0x537);
	data = (data << 10 | rem) ^ 0x5412;
	assert(data >> 15 == 0);

	int qrsize = qrcodegen_getSize(qrcode);
	/* First copy: column 8 upward, then row 8 rightward */
	for (int i = 0; i <= 5; i++)
		setModule(qrcode, 8, i, qrcodegen_getBit(data, i));
	setModule(qrcode, 8, 7, qrcodegen_getBit(data, 6));
	setModule(qrcode, 8, 8, qrcodegen_getBit(data, 7));
	setModule(qrcode, 7, 8, qrcodegen_getBit(data, 8));
	for (int i = 9; i < 15; i++)
		setModule(qrcode, 14 - i, 8, qrcodegen_getBit(data, i));
	/* Second copy: bottom-left and top-right */
	for (int i = 0; i < 8; i++)
		setModule(qrcode, qrsize - 1 - i, 8, qrcodegen_getBit(data, i));
	for (int i = 8; i < 15; i++)
		setModule(qrcode, 8, qrsize - 15 + i, qrcodegen_getBit(data, i));
	setModule(qrcode, 8, qrsize - 8, true);  /* dark module */
}

static void drawVersion(uint8_t qrcode[], int version) {
	if (version < 7)
		return;
	int rem = version;
	for (int i = 0; i < 12; i++)
		rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
	long bits = (long)version << 12 | rem;
	assert(bits >> 18 == 0);
	int qrsize = qrcodegen_getSize(qrcode);
	for (int i = 0; i < 18; i++) {
		bool bit = qrcodegen_getBit((int)bits, i);
		int a = qrsize - 11 + i % 3;
		int b = i / 3;
		setModule(qrcode, a, b, bit);
		setModule(qrcode, b, a, bit);
	}
}

static void drawLightFunctionModules(uint8_t qrcode[], int version) {
	drawTimingPatterns(qrcode);

	int qrsize = qrcodegen_getSize(qrcode);
	drawFinderPattern(qrcode, 3, 3);
	drawFinderPattern(qrcode, qrsize - 4, 3);
	drawFinderPattern(qrcode, 3, qrsize - 4);

	uint8_t alignPatPos[7];
	int numAlign = getAlignmentPatternPositions(version, alignPatPos);
	for (int i = 0; i < numAlign; i++) {
		for (int j = 0; j < numAlign; j++) {
			if (!((i == 0 && j == 0)
			      || (i == 0 && j == numAlign - 1)
			      || (i == numAlign - 1 && j == 0)))
				drawAlignmentPattern(qrcode, alignPatPos[i], alignPatPos[j]);
		}
	}

	drawFormatBits(qrcodegen_Ecc_LOW, 0, qrcode);  /* placeholder; overwritten later */
	drawVersion(qrcode, version);
}


/*---- Data codeword placement ----*/

static void drawCodewords(const uint8_t data[], int dataLen, uint8_t qrcode[]) {
	int qrsize = qrcodegen_getSize(qrcode);
	int i = 0;  /* bit index into data */
	for (int right = qrsize - 1; right >= 1; right -= 2) {
		if (right == 6)
			right = 5;
		for (int vert = 0; vert < qrsize; vert++) {
			for (int j = 0; j < 2; j++) {
				int x      = right - j;
				bool upward = ((right + 1) & 2) == 0;
				int y      = upward ? qrsize - 1 - vert : vert;
				if (!getModuleUnmasked(qrcode, x, y) && i < dataLen * 8) {
					bool dark = qrcodegen_getBit(data[i >> 3], 7 - (i & 7));
					setModule(qrcode, x, y, dark);
					i++;
				}
			}
		}
	}
	assert(i == dataLen * 8);
}


/*---- Masking ----*/

static void applyMask(const uint8_t functionModules[], uint8_t qrcode[], int mask) {
	assert(0 <= mask && mask <= 7);
	int qrsize = qrcodegen_getSize(qrcode);
	for (int y = 0; y < qrsize; y++) {
		for (int x = 0; x < qrsize; x++) {
			if (getModuleUnmasked(functionModules, x, y))
				continue;
			bool invert;
			switch (mask) {
				case 0: invert = (x + y) % 2 == 0;                    break;
				case 1: invert = y % 2 == 0;                          break;
				case 2: invert = x % 3 == 0;                          break;
				case 3: invert = (x + y) % 3 == 0;                    break;
				case 4: invert = (x / 3 + y / 2) % 2 == 0;           break;
				case 5: invert = x * y % 2 + x * y % 3 == 0;         break;
				case 6: invert = (x * y % 2 + x * y % 3) % 2 == 0;   break;
				case 7: invert = ((x + y) % 2 + x * y % 3) % 2 == 0; break;
				default: invert = false;
			}
			if (invert) {
				int index = y * qrsize + x;
				qrcode[index / 8 + 1] ^= (uint8_t)(1 << (7 - index % 8));
			}
		}
	}
}


/*---- Penalty scoring ----*/

static long getPenaltyScore(const uint8_t qrcode[]) {
	int qrsize = qrcodegen_getSize(qrcode);
	long result = 0;

	/* Penalty 1 & 3: runs of 5+ same-color in rows */
	for (int y = 0; y < qrsize; y++) {
		bool runColor = false;
		int runLen = 0;
		int runHistory[7] = {0, 0, 0, 0, 0, 0, 0};
		for (int x = 0; x < qrsize; x++) {
			if (qrcodegen_getModule(qrcode, x, y) == runColor) {
				runLen++;
				if (runLen == 5)
					result += 3;
				else if (runLen > 5)
					result++;
			} else {
				/* Check finder pattern */
				if (!runColor) {
					/* runHistory: [0]=current run length, pattern 1:1:3:1:1 */
					if (runHistory[1] >= 4 && runHistory[2] == 1
					        && runHistory[3] == 3 && runHistory[4] == 1
					        && runHistory[5] >= 1)
						result += 40;
				}
				memmove(&runHistory[1], &runHistory[0], 6 * sizeof(int));
				runHistory[0] = runLen;
				runColor = !runColor;
				runLen = 1;
			}
		}
		/* Flush last run */
		if (!runColor) {
			if (runHistory[1] >= 4 && runHistory[2] == 1
			        && runHistory[3] == 3 && runHistory[4] == 1
			        && runHistory[5] >= 1)
				result += 40;
		}
	}

	/* Penalty 1 & 3: runs in columns */
	for (int x = 0; x < qrsize; x++) {
		bool runColor = false;
		int runLen = 0;
		int runHistory[7] = {0, 0, 0, 0, 0, 0, 0};
		for (int y = 0; y < qrsize; y++) {
			if (qrcodegen_getModule(qrcode, x, y) == runColor) {
				runLen++;
				if (runLen == 5)
					result += 3;
				else if (runLen > 5)
					result++;
			} else {
				if (!runColor) {
					if (runHistory[1] >= 4 && runHistory[2] == 1
					        && runHistory[3] == 3 && runHistory[4] == 1
					        && runHistory[5] >= 1)
						result += 40;
				}
				memmove(&runHistory[1], &runHistory[0], 6 * sizeof(int));
				runHistory[0] = runLen;
				runColor = !runColor;
				runLen = 1;
			}
		}
		if (!runColor) {
			if (runHistory[1] >= 4 && runHistory[2] == 1
			        && runHistory[3] == 3 && runHistory[4] == 1
			        && runHistory[5] >= 1)
				result += 40;
		}
	}

	/* Penalty 2: 2x2 same-color blocks */
	for (int y = 0; y < qrsize - 1; y++) {
		for (int x = 0; x < qrsize - 1; x++) {
			bool color = qrcodegen_getModule(qrcode, x, y);
			if (color == qrcodegen_getModule(qrcode, x + 1, y)
			        && color == qrcodegen_getModule(qrcode, x, y + 1)
			        && color == qrcodegen_getModule(qrcode, x + 1, y + 1))
				result += 3;
		}
	}

	/* Penalty 4: proportion of dark modules */
	int dark = 0;
	for (int y = 0; y < qrsize; y++)
		for (int x = 0; x < qrsize; x++)
			if (qrcodegen_getModule(qrcode, x, y))
				dark++;
	int total = qrsize * qrsize;
	int k = (int)((abs(dark * 20 - total * 10) + total - 1) / total) - 1;
	result += k * 10;
	return result;
}


/*---- Segment helpers ----*/

void qrcodegen_appendBitsToBuffer(unsigned int val, int numBits,
		uint8_t buffer[], int *bitLen) {
	assert(0 <= numBits && numBits <= 16 && (unsigned long)val >> numBits == 0);
	for (int i = numBits - 1; i >= 0; i--, (*bitLen)++)
		buffer[*bitLen >> 3] |= (uint8_t)(((val >> i) & 1) << (7 - (*bitLen & 7)));
}

bool qrcodegen_isAlphanumeric(const char *text) {
	static const char CHARSET[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
	for (; *text != '\0'; text++) {
		const char *p;
		bool found = false;
		for (p = CHARSET; *p != '\0'; p++)
			if (*text == *p) { found = true; break; }
		if (!found)
			return false;
	}
	return true;
}

bool qrcodegen_isNumeric(const char *text) {
	for (; *text != '\0'; text++)
		if (*text < '0' || *text > '9')
			return false;
	return true;
}

struct qrcodegen_Segment qrcodegen_makeBytes(const uint8_t data[], size_t len,
		uint8_t buf[]) {
	assert(data != NULL || len == 0);
	struct qrcodegen_Segment result;
	result.mode      = qrcodegen_Mode_BYTE;
	result.numChars  = (int)len;
	result.bitLength = (int)(len * 8);
	if (len > 0)
		memcpy(buf, data, len);
	result.data = buf;
	return result;
}

struct qrcodegen_Segment qrcodegen_makeNumeric(const char *digits, uint8_t buf[]) {
	struct qrcodegen_Segment result;
	result.mode     = qrcodegen_Mode_NUMERIC;
	result.numChars = 0;
	int bitLen = 0;
	for (int i = 0; digits[i] != '\0'; ) {
		int accum = digits[i] - '0';  i++;
		int count = 1;
		if (digits[i] != '\0') {
			accum = accum * 10 + (digits[i] - '0');  i++;  count = 2;
			if (digits[i] != '\0') {
				accum = accum * 10 + (digits[i] - '0');  i++;  count = 3;
			}
		}
		qrcodegen_appendBitsToBuffer((unsigned)accum,
		    count == 3 ? 10 : count == 2 ? 7 : 4, buf, &bitLen);
		result.numChars += count;
	}
	result.bitLength = bitLen;
	result.data = buf;
	return result;
}

struct qrcodegen_Segment qrcodegen_makeAlphanumeric(const char *text, uint8_t buf[]) {
	static const char CHARSET[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ $%*+-./:";
	struct qrcodegen_Segment result;
	result.mode     = qrcodegen_Mode_ALPHANUMERIC;
	result.numChars = 0;
	int bitLen = 0;
	for (; *text != '\0'; ) {
		int c0 = -1, c1 = -1, k;
		for (k = 0; CHARSET[k] != '\0'; k++)
			if (*text == CHARSET[k]) { c0 = k; break; }
		assert(c0 != -1);
		text++;  result.numChars++;
		if (*text != '\0') {
			for (k = 0; CHARSET[k] != '\0'; k++)
				if (*text == CHARSET[k]) { c1 = k; break; }
		}
		if (c1 != -1) {
			qrcodegen_appendBitsToBuffer((unsigned)(c0 * 45 + c1), 11, buf, &bitLen);
			text++;  result.numChars++;
		} else {
			qrcodegen_appendBitsToBuffer((unsigned)c0, 6, buf, &bitLen);
		}
	}
	result.bitLength = bitLen;
	result.data = buf;
	return result;
}
