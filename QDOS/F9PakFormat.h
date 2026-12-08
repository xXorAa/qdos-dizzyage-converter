#ifndef F9_PAK_FORMAT_H
#define F9_PAK_FORMAT_H

#define F9_PAK_VERSION 2
#define F9_PAK_COMPRESSED 1
#define F9_PAK_PROTECTED 2
#define F9_PAK_HEADER_SIZE 28
#define F9_PAK_ENTRY_SIZE 16

/* PAK v2 stores 32-bit values in little-endian order at byte offsets. */
static unsigned long f9_pak_read32(const unsigned char *bytes)
{
    return (unsigned long)bytes[0] |
           (unsigned long)bytes[1] << 8 |
           (unsigned long)bytes[2] << 16 |
           (unsigned long)bytes[3] << 24;
}

#endif
