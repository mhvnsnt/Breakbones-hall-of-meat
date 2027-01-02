// The film that shows while a level loads, for the thread that draws it without the GPU (core/screen_film.h, blocks in rows).
//
//   ffmpeg -i loadingfaith01.mp4 -f rawvideo -pix_fmt rgb24 - | me_cook_loading_film WIDTH HEIGHT RATE NAME OUTPUT
//
// The pictures come from the player's own film, so the output is a part of the player's data.
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

#include "core/screen_film.h"
#include "host/bc1_encode.h"

int main(int argc, char** argv) {
    using namespace amr;
    if (argc != 6) return std::fprintf(stderr, "usage: me_cook_loading_film WIDTH HEIGHT RATE NAME OUTPUT < rgb24\n"), 2;
#ifdef _WIN32
    _setmode(_fileno(stdin), _O_BINARY);
#endif
    const int width = std::atoi(argv[1]), height = std::atoi(argv[2]);
    const float rate = float(std::atof(argv[3]));
    if (width < 4 || height < 4 || width > 1024 || height > 1024 || width % 4 || height % 4 || !(rate > 0 && rate <= 60))
        return std::fprintf(stderr, "wrong size or rate\n"), 2;
    ScreenFilmWriter film(width, height, rate, kScreenFilmLoops | kScreenFilmStarts | kScreenFilmRows, argv[4]);
    std::vector<uint8_t> rgb(size_t(width) * size_t(height) * 3), blocks(size_t(width) * size_t(height) / 2);
    int pictures = 0;
    for (size_t got; (got = std::fread(rgb.data(), 1, rgb.size(), stdin)) != 0; ++pictures) {
        if (got != rgb.size()) return std::fprintf(stderr, "picture %d is cut\n", pictures), 1;
        uint8_t* out = blocks.data();
        for (int by = 0; by < height; by += 4)
            for (int bx = 0; bx < width; bx += 4, out += 8) {
                uint8_t px[16][3];
                for (int i = 0; i < 16; ++i)
                    for (int k = 0; k < 3; ++k) px[i][k] = rgb[size_t((by + i / 4) * width + bx + i % 4) * 3 + size_t(k)];
                encode_bc1_block(px, out);
            }
        if (!film.add(blocks)) return std::fprintf(stderr, "picture %d cannot be packed\n", pictures), 1;
    }
    if (!pictures) return std::fprintf(stderr, "no picture\n"), 1;
    const auto bytes = film.finish();
    std::ofstream file(argv[5], std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()), std::streamsize(bytes.size()));
    file.close();
    if (!file) return std::fprintf(stderr, "cannot write %s\n", argv[5]), 1;
    std::printf("%s\t%d pictures\t%zu bytes\t%.0f bytes a second\n", argv[4], pictures, bytes.size(), double(bytes.size()) * rate / pictures);
}
