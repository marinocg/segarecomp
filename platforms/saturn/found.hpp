#pragma once
// Programs a game unpacks or writes into memory by itself (ADR 0424). No file of the disc holds
// them, so a program that meets one stops and leaves its memory in a private folder of the player;
// the next build compiles that code like any other. Nothing is interpreted, and the folder's
// content never leaves the machine it was written on.
#include "discover.hpp"
#include "found_file.hpp"
#include <set>

namespace segarecomp::saturn {
// Tells what in a memory is known already.
class KnownCode {
  static constexpr size_t kPiece = 16;
  std::set<std::array<uint8_t, kPiece>> pieces;

public:
  void add(std::span<const uint8_t> b) {
    std::array<uint8_t, kPiece> piece;
    for (size_t at = 0; at + kPiece <= b.size(); at += 4) {
      std::copy_n(b.begin() + static_cast<std::ptrdiff_t>(at), kPiece, piece.begin());
      if (std::any_of(piece.begin(), piece.end(), [&](uint8_t v) { return v != piece[0]; }))
        pieces.insert(piece);
    }
  }
  // The unknown program around the PC, or nothing if that place is known or holds no code.
  std::optional<FoundModule> module(const Found &found) const {
    enum : uint8_t { unknown, known, zero };
    std::vector<uint8_t> kind(found.bytes.size() / kPiece);
    for (size_t k = 0; k < kind.size(); ++k) {
      std::array<uint8_t, kPiece> piece;
      std::copy_n(found.bytes.begin() + static_cast<std::ptrdiff_t>(k * kPiece), kPiece,
                  piece.begin());
      kind[k] = std::all_of(piece.begin(), piece.end(), [](uint8_t v) { return !v; }) ? zero
                : pieces.count(piece)                                                 ? known
                                                                                      : unknown;
    }
    const size_t here = (found.pc - found.base) / kPiece;
    if (kind[here] == zero)
      return {};
    // It ends where 4 KiB of something known begin, or 1 KiB of nothing. Less than that is a
    // library both programs carry.
    constexpr size_t kLongKnown = 256, kLongZero = 64;
    size_t low = here, high = here;
    while (low && kind[low - 1] == known)
      --low;
    while (high + 1 < kind.size() && kind[high + 1] == known)
      ++high;
    if (kind[here] == known && high - low >= kLongKnown)
      return {};
    const auto edge = [&](int step) {
      size_t last = here, same = 0;
      uint8_t what = unknown;
      for (size_t k = here; step < 0 ? k > 0 : k + 1 < kind.size();) {
        k = step < 0 ? k - 1 : k + 1;
        same = kind[k] == what ? same + 1 : 1;
        what = kind[k];
        if (what == unknown)
          last = k;
        else if (same >= (what == known ? kLongKnown : kLongZero))
          break;
      }
      return last;
    };
    size_t first = edge(-1), last = edge(1);
    if (8 * static_cast<size_t>(std::count(kind.begin() + static_cast<std::ptrdiff_t>(first),
                                           kind.begin() + static_cast<std::ptrdiff_t>(last + 1),
                                           uint8_t{unknown})) <
        last + 1 - first)
      return {}; // a small file, not a new program
    // The binder tells programs apart by a run of bytes. A smaller one takes what lies around it.
    constexpr size_t kLeast = 256 / kPiece;
    last = std::min(std::max(last, here + kLeast), kind.size() - 1);
    if (last - here < kLeast)
      first = std::min(first, last - 2 * kLeast);
    FoundModule out;
    out.base = found.base + static_cast<uint32_t>(first * kPiece);
    out.bytes.assign(found.bytes.begin() + static_cast<std::ptrdiff_t>(first * kPiece),
                     found.bytes.begin() + static_cast<std::ptrdiff_t>((last + 1) * kPiece));
    CodeFinder finder(out.bytes);
    const uint32_t entry[] = {found.pc - out.base};
    out.roots = finder.find(entry, out.base).roots;
    if (!finder.is_code(entry[0]) && runs_from(out.bytes, entry[0]).size() < 4)
      return {};
    out.entered = {entry[0]};
    return out;
  }
};
} // namespace segarecomp::saturn
