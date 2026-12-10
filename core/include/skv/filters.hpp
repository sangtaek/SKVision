// SKVision core: basic image operators.
#pragma once
#include "skv/image.hpp"

namespace skv {

// Separable Gaussian blur with border replication. sigma <= 0 returns a copy.
ImageF gaussianBlur(const ImageF& src, double sigma);
ImageU8 gaussianBlur(const ImageU8& src, double sigma);

// Blur (sigma ~1) and subsample by 2. Pixel (x,y) of the output covers input (2x+0.5, 2y+0.5).
ImageF pyrDown(const ImageF& src);

// 3x3 Sobel, normalised so the result is in grey levels per pixel.
void sobel(const ImageF& src, ImageF& gx, ImageF& gy);

// Binary threshold: 255 where lo <= v <= hi, else 0.
ImageU8 threshold(const ImageU8& src, int lo, int hi);
int otsuThreshold(const ImageU8& src);

// Morphology with a square (2r+1) structuring element on a binary (0/255) image.
ImageU8 dilate(const ImageU8& src, int r);
ImageU8 erode(const ImageU8& src, int r);

}  // namespace skv
