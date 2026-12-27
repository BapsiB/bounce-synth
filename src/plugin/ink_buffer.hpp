// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// B5.2 (D34 (a)): the ink buffer of the Cuicui raked-ink pages (`sand.js`, cut down in
// tools/style-studies/ink.js), ported to C++. JUCE-free; the editor's InkCanvas copies the
// changed tiles into a juce::Image.
//
//  - One 16-bit count per device pixel: how much ink lies there. A grain is a small square
//    stamped in whole numbers; lifting it is the same call with the opposite sign, so the two
//    cancel exactly (in any order, through wrap-around), and a moving grain leaves nothing
//    behind.
//  - A lookup table turns a count into a colour, with the paper baked in (opaque): more than
//    full ink is a pile, darker on white paper, brighter on dark paper (D33: both papers).
//  - Only the 64 x 64 px tiles a stamp touched are copied out at the next flush.
//
// Message thread only. stamp() and flush() do not allocate; resize() does.

#include <array>
#include <cstdint>
#include <vector>

namespace bounce::plugin::ink {

inline constexpr int kTileBits = 6;
inline constexpr int kTile = 1 << kTileBits;  // device px
inline constexpr int kFull = 255;              // one grain's ink over a whole pixel
inline constexpr int kLutLength = kFull * 14;  // a count past the end draws as the last entry

enum class Paper { White, Dark };

struct Rgb {
  std::uint8_t r = 0;
  std::uint8_t g = 0;
  std::uint8_t b = 0;
};

// One paper of D33, as ink.js and study.css define them.
struct PaperStyle {
  Rgb paper;        // count 0
  Rgb ink;          // full ink
  Rgb pile;         // where piles tend
  double pile_from; // piles start at this many full inks
  double pile_span; // and reach `pile` this many full inks later
};

const PaperStyle& paper_style(Paper p);

// One opaque colour per ink count, packed 0xAARRGGBB (JUCE's PixelARGB as a 32-bit word;
// opaque, so premultiplied or not makes no difference).
using Lut = std::array<std::uint32_t, kLutLength>;

// Built once per paper, on first use.
const Lut& lut(Paper p);

// A rectangle in device pixels.
struct PixelRect {
  int x = 0;
  int y = 0;
  int w = 0;
  int h = 0;
};

// A group of grains stamped once, kept as counts on whole device pixels (a pebble). Adding it
// at an anchor and taking it away again cancel exactly, like single grains, and cost one
// addition per pixel instead of one stamp per grain; the price is that it moves in whole
// device pixels.
struct InkPatch {
  int w = 0;  // device px
  int h = 0;
  int ox = 0; // from the anchor to the patch's top-left corner, device px
  int oy = 0;
  std::vector<std::uint16_t> counts; // w x h, row by row
};

// Stamps `n` grains (centres x, y and sides s in logical px about the anchor, at `share` of
// full ink) at `density` into a patch, as InkBuffer::stamp() would. Allocates.
InkPatch make_patch(const float* x, const float* y, const float* s, int n, double share,
                    double density);

class InkBuffer {
public:
  // `width` x `height` logical px at `density` device px per logical px (2 on a Retina
  // display). The counts start at zero and every tile is dirty. Allocates.
  void resize(int width, int height, double density);

  int width() const noexcept { return width_; }    // logical px
  int height() const noexcept { return height_; }  // logical px
  double density() const noexcept { return k_; }
  int device_width() const noexcept { return pw_; }
  int device_height() const noexcept { return ph_; }

  // Adds (sign +1) or lifts (sign -1) one square grain of side `side` logical px centred on
  // (x, y) logical px, at `share` of full ink. The same call with the other sign undoes it
  // exactly. Grains wholly off the buffer, with a coordinate that is not a number, or with a
  // negative side or share, are refused (and not counted); a grain partly off is clipped.
  void stamp(double x, double y, double side, int sign, double share = 1.0) noexcept;

  // Adds (sign +1) or takes away (sign -1) `patch` with its anchor on device pixel (ax, ay).
  // Clipped at the edges; the same call with the other sign undoes it exactly.
  void add_patch(const InkPatch& patch, int ax, int ay, int sign) noexcept;

  // One vertical strip of soft ink in device pixels. A fractional top
  // interpolates between rows. The opposite sign lifts it exactly.
  void add_column(int x, double top, const std::uint8_t* src, int n, int sign) noexcept;

  // Every tile dirty (after a paper change).
  void mark_all() noexcept;
  // All counts to zero, every tile dirty.
  void clear() noexcept;

  // Writes the colour of every dirty tile into `dst` (rows of `stride` 32-bit pixels,
  // at least device_width() x device_height()) and forgets them. Returns how many tiles;
  // their rectangles stay readable through flushed() until the next flush.
  int flush(std::uint32_t* dst, int stride, const Lut& table) noexcept;

  int dirty_tiles() const noexcept { return n_dirty_; }
  int flushed_count() const noexcept { return n_flushed_; }
  PixelRect flushed(int i) const noexcept { return tile_rect(flushed_[static_cast<std::size_t>(i)]); }
  PixelRect tile_rect(int tile) const noexcept;

  // Grain stamps accepted since the last reset_stamps() (lifts included), and patches
  // added or taken away.
  long stamps() const noexcept { return stamps_; }
  long patches() const noexcept { return patches_; }
  void reset_stamps() noexcept {
    stamps_ = 0;
    patches_ = 0;
  }

  std::uint16_t count(int px, int py) const noexcept {
    return counts_[static_cast<std::size_t>(py) * static_cast<std::size_t>(pw_) +
                   static_cast<std::size_t>(px)];
  }
  const std::vector<std::uint16_t>& counts() const noexcept { return counts_; }

private:
  void mark_tiles(int x0, int x1, int y0, int y1) noexcept; // device px, inclusive

  int width_ = 0;
  int height_ = 0;
  double k_ = 1.0;
  int pw_ = 0;
  int ph_ = 0;
  int tw_ = 0;
  int th_ = 0;
  std::vector<std::uint16_t> counts_;
  std::vector<std::uint8_t> is_dirty_;
  std::vector<int> dirty_;   // tile indices, n_dirty_ of them
  std::vector<int> flushed_; // the last flush's, n_flushed_ of them
  int n_dirty_ = 0;
  int n_flushed_ = 0;
  long stamps_ = 0;
  long patches_ = 0;
};

} // namespace bounce::plugin::ink
