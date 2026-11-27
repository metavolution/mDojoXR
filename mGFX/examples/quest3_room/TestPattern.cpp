#include "TestPattern.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace quest3_room {
namespace {

struct Color {
    std::uint8_t r, g, b;
};

constexpr int width = static_cast<int>(TestPattern::width);
constexpr int height = static_cast<int>(TestPattern::height);
constexpr int centerX = width / 2;
constexpr int centerY = height / 2;
constexpr Color ink{22, 25, 29};
constexpr Color paper{202, 202, 194};
constexpr Color grid{140, 143, 141};

class Canvas {
public:
    explicit Canvas(TestPattern& image) : image_(image) {}

    void pixel(int x, int y, Color color) {
        if (x < 0 || x >= width || y < 0 || y >= height) return;
        const auto offset = (static_cast<std::size_t>(y) * width + x) * 4;
        image_.rgba[offset] = color.r;
        image_.rgba[offset + 1] = color.g;
        image_.rgba[offset + 2] = color.b;
        image_.rgba[offset + 3] = 255;
    }

    // Rectangles use a half-open interval, so adjoining panels share no pixels.
    void rect(int x0, int y0, int x1, int y1, Color color) {
        x0 = std::clamp(x0, 0, width);
        x1 = std::clamp(x1, 0, width);
        y0 = std::clamp(y0, 0, height);
        y1 = std::clamp(y1, 0, height);
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) pixel(x, y, color);
    }

    void disc(int cx, int cy, int radius, Color color) {
        const int radius2 = radius * radius;
        for (int y = cy - radius; y <= cy + radius; ++y)
            for (int x = cx - radius; x <= cx + radius; ++x)
                if ((x - cx) * (x - cx) + (y - cy) * (y - cy) <= radius2)
                    pixel(x, y, color);
    }

private:
    TestPattern& image_;
};

void drawGrid(Canvas& canvas) {
    canvas.rect(0, 0, width, height, Color{67, 72, 76});
    // A 64-pixel pitch gives square cells and exposes aspect distortion.
    for (int x = centerX % 64; x < width; x += 64)
        canvas.rect(x - 1, 0, x + 1, height, Color{103, 108, 110});
    for (int y = centerY % 64; y < height; y += 64)
        canvas.rect(0, y - 1, width, y + 1, Color{103, 108, 110});
    canvas.disc(centerX, centerY, 296, ink);
    canvas.disc(centerX, centerY, 291, paper);

    // Continue the crosshatch inside the circular field, clipped by its radius.
    constexpr int radius = 289;
    for (int y = centerY - radius; y <= centerY + radius; ++y) {
        for (int x = centerX - radius; x <= centerX + radius; ++x) {
            const int dx = x - centerX;
            const int dy = y - centerY;
            if (dx * dx + dy * dy <= radius * radius &&
                ((dx % 64 >= -1 && dx % 64 <= 1) ||
                 (dy % 64 >= -1 && dy % 64 <= 1)))
                canvas.pixel(x, y, grid);
        }
    }
}

void drawCenter(Canvas& canvas) {
    // A dark keyline separates the measured patches from the alignment grid.
    canvas.rect(258, 228, 766, 540, ink);
    canvas.rect(266, 236, 758, 532, Color{238, 238, 231});

    constexpr std::array<Color, 8> bars{{
        {235, 235, 235}, {235, 220, 34}, {35, 210, 210}, {35, 195, 64},
        {210, 45, 190}, {210, 44, 45}, {36, 63, 208}, {20, 20, 20}
    }};
    for (int i = 0; i < static_cast<int>(bars.size()); ++i) {
        const int x0 = 274 + i * 59;
        canvas.rect(x0, 244, x0 + 59, 342, bars[i]);
    }
    canvas.rect(274, 350, 746, 356, ink);

    // Equal-width steps span black to white, independently of the color bars.
    for (int i = 0; i < 8; ++i) {
        const auto level = static_cast<std::uint8_t>(i * 255 / 7);
        canvas.rect(274 + i * 59, 364, 274 + (i + 1) * 59, 406,
                    Color{level, level, level});
    }

    // Six spatial frequencies, from broad lines to one-pixel stripes. The
    // narrowing height makes each patch a resolution wedge without antialiasing.
    constexpr std::array<int, 6> periods{16, 12, 8, 6, 4, 2};
    for (int i = 0; i < 6; ++i) {
        const int x0 = 274 + i * 78;
        for (int y = 418; y < 510; ++y) {
            const int halfHeight = 76 * (y - 418) / 184;
            for (int x = x0; x < x0 + 76; ++x) {
                if (x >= x0 + 38 - halfHeight && x < x0 + 38 + halfHeight)
                    canvas.pixel(x, y, ((x - x0) % periods[i] < periods[i] / 2)
                                           ? ink : Color{245, 245, 240});
            }
        }
    }
    canvas.rect(274, 515, 746, 522, ink);
}

void drawMarkers(Canvas& canvas) {
    // Differently sized and colored corner marks make flips and rotations clear.
    canvas.rect(18, 18, 88, 31, Color{231, 77, 69});
    canvas.rect(18, 18, 31, 88, Color{231, 77, 69});
    canvas.rect(936, 18, 1006, 31, Color{73, 204, 132});
    canvas.rect(993, 18, 1006, 72, Color{73, 204, 132});
    canvas.rect(18, 737, 72, 750, Color{77, 150, 231});
    canvas.rect(18, 680, 31, 750, Color{77, 150, 231});
    canvas.rect(936, 737, 1006, 750, Color{232, 193, 65});
    canvas.rect(993, 680, 1006, 750, Color{232, 193, 65});
    canvas.rect(959, 703, 975, 719, Color{232, 193, 65});

    // Alternating edge ticks make overscan and centering easy to inspect.
    for (int x = 128; x <= 896; x += 64) {
        const int length = x == centerX ? 24 : 12;
        canvas.rect(x - 2, 0, x + 2, length, paper);
        canvas.rect(x - 2, height - length, x + 2, height, paper);
    }
    for (int y = 128; y <= 640; y += 64) {
        const int length = y == centerY ? 24 : 12;
        canvas.rect(0, y - 2, length, y + 2, paper);
        canvas.rect(width - length, y - 2, width, y + 2, paper);
    }
}

} // namespace

TestPattern makeClassicTestCard() {
    TestPattern image;
    image.rgba.resize(static_cast<std::size_t>(TestPattern::width) * TestPattern::height * 4);
    Canvas canvas(image);
    drawGrid(canvas);
    drawCenter(canvas);
    drawMarkers(canvas);
    return image;
}

} // namespace quest3_room
