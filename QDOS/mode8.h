#ifndef DIZZY_QDOS_MODE8_H
#define DIZZY_QDOS_MODE8_H

/* The dither phase is relative to the top of the game view. */
static unsigned short diz_mode8_word(unsigned int pixel, int row, int column)
{
    static const unsigned char dither[2][4] = {{0, 4, 0, 4}, {6, 2, 6, 2}};
    unsigned int level = dither[row & 1][column];
    unsigned int color = ((pixel >> 5) > level ? 4 : 0) |
                         (((pixel >> 2) & 7) > level ? 2 : 0) |
                         (((pixel & 3) * 2 > level || (pixel & 3) == 3) ? 1 : 0);
    return ((color & 4) << (13 - column * 2)) | ((color & 3) << (6 - column * 2));
}

#endif
