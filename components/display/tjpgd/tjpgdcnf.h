/*----------------------------------------------*/
/* TJpgDec System Configurations R0.03          */
/*----------------------------------------------*/

/* NecRadio settings. tjpgd.c and tjpgd.h are ChaN's R0.03, unmodified:
 * http://elm-chan.org/fsw/tjpgd/00index.html
 * Users: weather clips (wx_clip.c) and station logos (logo.c). Both read the
 * output as uint16_t RGB565 and ask jd_decomp() for a reduced size, so
 * JD_FORMAT and JD_USE_SCALE cannot be changed without changing them too. */

#define JD_SZBUF        512
/* Size of the stream input buffer, bytes */

#define JD_FORMAT       1
/* Output pixel format
/  0: RGB888 (24-bit/pix)
/  1: RGB565 (16-bit/pix)
/  2: Grayscale (8-bit/pix)
*/

#define JD_USE_SCALE    1
/* Output descaling by 1/2, 1/4 and 1/8
/  0: Disable
/  1: Enable
*/

#define JD_TBLCLIP      1
/* Table conversion for saturation arithmetic: faster, about 1 KB more code
/  0: Disable
/  1: Enable
*/

#define JD_FASTDECODE   1
/* Optimization level
/  0: Basic, for 8/16-bit MCUs
/  1: + 32-bit barrel shifter, for 32-bit MCUs such as the ESP32-S3
/  2: + Huffman lookup tables (needs 6 << HUFF_BIT more bytes of work pool)
*/
