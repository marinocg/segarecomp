#include "segarecomp/chd.hpp"

#include "patch_archive.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <optional>
#include <random>
#include <string_view>

namespace segarecomp {
namespace {

using Bytes = std::vector<std::uint8_t>;
using View = std::span<const std::uint8_t>;

constexpr std::uint32_t kFrameBytes = 2448, kSectorBytes = 2352, kSubcodeBytes = 96;
constexpr std::uint32_t kMaxHunkBytes = 1U << 20U;
constexpr std::uint32_t kMaxFrames = 600000;  // a CD has up to 450000 (99 minutes), a GD-ROM about 549300
constexpr std::uint32_t kMaxMapBytes = 16U << 20U;
constexpr std::uint32_t tag(const char (&t)[5]) {
  return static_cast<std::uint32_t>(static_cast<unsigned char>(t[0])) << 24U | static_cast<std::uint32_t>(static_cast<unsigned char>(t[1])) << 16U |
         static_cast<std::uint32_t>(static_cast<unsigned char>(t[2])) << 8U | static_cast<unsigned char>(t[3]);
}

struct Failure {
  std::string text;
};
[[noreturn]] void fail(std::string text) { throw Failure{std::move(text)}; }

// The sync pattern and the P/Q error correction of a Mode 1 sector (ECMA-130), which a CD compressor removes when the
// drive can recompute them. A Mode 2 sector counts its header as zero.
void restore_sync_and_ecc(std::uint8_t *sector) {
  static const auto tables = [] {
    std::array<std::array<std::uint8_t, 256>, 2> t{};
    for (unsigned i = 0; i < 256; ++i) {
      const unsigned j = ((i << 1U) ^ ((i & 0x80U) ? 0x11DU : 0U)) & 0xFFU;
      t[0][i] = static_cast<std::uint8_t>(j);
      t[1][i ^ j] = static_cast<std::uint8_t>(i);
    }
    return t;
  }();
  sector[0] = 0, sector[11] = 0;
  std::fill_n(sector + 1, 10, std::uint8_t{0xFF});
  const auto parity = [&](unsigned majors, unsigned minors, unsigned major_step, unsigned minor_step, std::uint8_t *out) {
    const unsigned size = majors * minors;
    for (unsigned major = 0; major < majors; ++major) {
      unsigned at = (major >> 1U) * major_step + (major & 1U);
      std::uint8_t a = 0, b = 0;
      for (unsigned minor = 0; minor < minors; ++minor) {
        const std::uint8_t byte = at < 4 && sector[15] == 2 ? 0 : sector[12 + at];
        at += minor_step;
        if (at >= size) at -= size;
        a = tables[0][a ^ byte];
        b ^= byte;
      }
      a = tables[1][tables[0][a] ^ b];
      out[major] = a;
      out[major + majors] = a ^ b;
    }
  };
  parity(86, 24, 2, 86, sector + 0x81C);
  parity(52, 43, 86, 88, sector + 0x8C8);
}

std::uint64_t be(View data, std::size_t at, unsigned width) {
  if (at > data.size() || width > data.size() - at) fail("a truncated CHD");
  std::uint64_t value = 0;
  for (unsigned i = 0; i < width; ++i) value = value << 8U | data[at + i];
  return value;
}

std::uint16_t crc16(View data) {
  std::uint16_t crc = 0xffff;
  for (std::uint8_t byte : data) {
    crc = static_cast<std::uint16_t>(crc ^ (static_cast<std::uint32_t>(byte) << 8U));
    for (int i = 0; i < 8; ++i) crc = static_cast<std::uint16_t>((static_cast<std::uint32_t>(crc) << 1U) ^ ((crc & 0x8000U) ? 0x1021U : 0U));
  }
  return crc;
}

// Most significant bit first.
class Bits {
 public:
  explicit Bits(View data) : data_(data) {}
  std::uint32_t read(unsigned count) {
    std::uint32_t value = 0;
    while (count--) {
      if (at_ >= data_.size() * 8) fail("a truncated CHD map");
      value = value << 1U | ((data_[at_ >> 3U] >> (7U - (at_ & 7U))) & 1U);
      ++at_;
    }
    return value;
  }

 private:
  View data_;
  std::size_t at_ = 0;
};

// The 16-symbol canonical code of the hunk map.
class MapCode {
 public:
  explicit MapCode(Bits &bits) {
    unsigned count = 0;
    while (count < 16) {
      std::uint32_t length = bits.read(4), repeat = 1;
      if (length == 1) {
        length = bits.read(4);
        if (length != 1) repeat = bits.read(4) + 3;
      }
      if (repeat > 16 - count) fail("an invalid CHD map code");
      while (repeat--) lengths_[count++] = static_cast<std::uint8_t>(length);
    }
    std::array<std::uint32_t, 17> histogram{};
    for (auto length : lengths_) ++histogram[length];
    std::uint32_t start = 0;
    for (unsigned length = 16; length; --length) {
      std::uint32_t next = (start + histogram[length]) >> 1U;
      if (length != 1 && next * 2 != start + histogram[length]) fail("an invalid CHD map code");
      histogram[length] = start;
      start = next;
    }
    for (unsigned i = 0; i < 16; ++i)
      if (lengths_[i]) codes_[i] = histogram[lengths_[i]]++;
  }
  unsigned read(Bits &bits) const {
    std::uint32_t code = 0;
    for (unsigned length = 1; length <= 16; ++length) {
      code = code << 1U | bits.read(1);
      for (unsigned i = 0; i < 16; ++i)
        if (lengths_[i] == length && codes_[i] == code) return i;
    }
    fail("an invalid CHD map code");
  }

 private:
  std::array<std::uint8_t, 16> lengths_{};
  std::array<std::uint32_t, 16> codes_{};
};

// A raw LZMA1 stream (LZMA specification, public domain) with the fixed properties CHD uses: lc 3, lp 0, pb 2 and
// a known output size without an end marker. The output is its own dictionary.
class Lzma {
 public:
  Lzma(View in, std::span<std::uint8_t> out) : in_(in), out_(out) {
    auto reset = [](auto &models) { std::fill(models.begin(), models.end(), std::uint16_t{1024}); };
    for (auto &m : match_) reset(m);
    for (auto &m : rep0_long_) reset(m);
    for (auto &m : slot_) reset(m);
    reset(rep_), reset(rep0_), reset(rep1_), reset(rep2_), reset(special_), reset(align_), reset(literal_);
    lengths_.reset(), rep_lengths_.reset();
    if (byte() != 0) fail("a damaged LZMA hunk");
    for (int i = 0; i < 4; ++i) code_ = code_ << 8U | byte();
  }

  void run() {
    std::array<std::uint32_t, 4> reps{};
    unsigned state = 0;
    std::size_t at = 0;
    while (at < out_.size()) {
      const unsigned position = static_cast<unsigned>(at & 3U);
      if (!bit(match_[state][position])) {
        const unsigned previous = at ? out_[at - 1] : 0U;
        std::uint16_t *models = &literal_[0x300U * (previous >> 5U)];
        unsigned symbol = 1;
        if (state >= 7) {
          unsigned match = out_[at - reps[0] - 1];
          while (symbol < 0x100) {
            const unsigned expected = (match >> 7U) & 1U;
            match <<= 1U;
            const unsigned got = bit(models[((1U + expected) << 8U) + symbol]);
            symbol = symbol << 1U | got;
            if (got != expected) break;
          }
        }
        while (symbol < 0x100) symbol = symbol << 1U | bit(models[symbol]);
        out_[at++] = static_cast<std::uint8_t>(symbol);
        state = state < 4 ? 0 : state < 10 ? state - 3 : state - 6;
        continue;
      }
      std::uint32_t length = 0;
      if (bit(rep_[state])) {
        if (!bit(rep0_[state])) {
          if (!bit(rep0_long_[state][position])) {
            check(reps[0], at);
            state = state < 7 ? 9 : 11;
            out_[at] = out_[at - reps[0] - 1];
            ++at;
            continue;
          }
        } else {
          std::uint32_t distance = 0;
          if (!bit(rep1_[state])) distance = reps[1];
          else {
            if (!bit(rep2_[state])) distance = reps[2];
            else distance = reps[3], reps[3] = reps[2];
            reps[2] = reps[1];
          }
          reps[1] = reps[0];
          reps[0] = distance;
        }
        length = rep_lengths_.read(*this, position);
        state = state < 7 ? 8 : 11;
      } else {
        reps[3] = reps[2], reps[2] = reps[1], reps[1] = reps[0];
        length = lengths_.read(*this, position);
        state = state < 7 ? 7 : 10;
        reps[0] = distance(length);
      }
      length += 2;
      check(reps[0], at);
      if (length > out_.size() - at) fail("a damaged LZMA hunk");
      while (length--) {
        out_[at] = out_[at - reps[0] - 1];
        ++at;
      }
    }
  }

 private:
  struct Lengths {
    std::array<std::uint16_t, 2> choice{};
    std::array<std::array<std::uint16_t, 8>, 4> low{}, mid{};
    std::array<std::uint16_t, 256> high{};
    void reset() {
      choice.fill(1024), high.fill(1024);
      for (auto &m : low) m.fill(1024);
      for (auto &m : mid) m.fill(1024);
    }
    std::uint32_t read(Lzma &z, unsigned position) {
      if (!z.bit(choice[0])) return z.tree(low[position].data(), 3);
      if (!z.bit(choice[1])) return 8 + z.tree(mid[position].data(), 3);
      return 16 + z.tree(high.data(), 8);
    }
  };

  static void check(std::uint32_t distance, std::size_t at) {
    if (distance >= at) fail("a damaged LZMA hunk");
  }
  // Reading past the end yields zeros a bounded number of times: a valid stream never needs them to finish.
  std::uint8_t byte() {
    if (next_ < in_.size()) return in_[next_++];
    if (++overrun_ > 5) fail("a truncated LZMA hunk");
    return 0;
  }
  void normalize() {
    if (range_ < (1U << 24U)) range_ <<= 8U, code_ = code_ << 8U | byte();
  }
  unsigned bit(std::uint16_t &model) {
    const std::uint32_t bound = (range_ >> 11U) * model;
    unsigned result = 0;
    if (code_ < bound) range_ = bound, model = static_cast<std::uint16_t>(model + ((2048U - model) >> 5U));
    else range_ -= bound, code_ -= bound, model = static_cast<std::uint16_t>(model - (model >> 5U)), result = 1;
    normalize();
    return result;
  }
  std::uint32_t tree(std::uint16_t *models, unsigned bits) {
    std::uint32_t symbol = 1;
    for (unsigned i = 0; i < bits; ++i) symbol = symbol << 1U | bit(models[symbol]);
    return symbol - (1U << bits);
  }
  std::uint32_t reverse(std::uint16_t *models, unsigned bits) {
    std::uint32_t symbol = 1, value = 0;
    for (unsigned i = 0; i < bits; ++i) {
      const unsigned b = bit(models[symbol]);
      symbol = symbol << 1U | b;
      value |= b << i;
    }
    return value;
  }
  std::uint32_t distance(std::uint32_t length) {
    const std::uint32_t slot = tree(slot_[std::min<std::uint32_t>(length, 3)].data(), 6);
    if (slot < 4) return slot;
    const unsigned direct = (slot >> 1U) - 1;
    std::uint32_t value = (2U | (slot & 1U)) << direct;
    if (slot < 14) return value + reverse(special_.data() + value - slot, direct);
    std::uint32_t high = 0;
    for (unsigned i = 0; i < direct - 4; ++i) {
      range_ >>= 1U;
      const bool set = code_ >= range_;
      if (set) code_ -= range_;
      high = high << 1U | (set ? 1U : 0U);
      normalize();
    }
    return value + (high << 4U) + reverse(align_.data(), 4);
  }

  View in_;
  std::span<std::uint8_t> out_;
  std::size_t next_ = 0;
  unsigned overrun_ = 0;
  std::uint32_t range_ = 0xffffffffU, code_ = 0;
  std::array<std::array<std::uint16_t, 4>, 12> match_{}, rep0_long_{};
  std::array<std::uint16_t, 12> rep_{}, rep0_{}, rep1_{}, rep2_{};
  std::array<std::array<std::uint16_t, 64>, 4> slot_{};
  std::array<std::uint16_t, 128> special_{};
  std::array<std::uint16_t, 16> align_{};
  std::array<std::uint16_t, 0x300 * 8> literal_{};
  Lengths lengths_, rep_lengths_;
};

// Bare FLAC frames (RFC 9639) of 16-bit stereo without a stream header, as a CHD stores them. A decoder for exactly
// that: other channel counts or sample sizes are refused. Samples are written big-endian. Returns the bytes consumed.
class Flac {
 public:
  explicit Flac(View in) : in_(in) {}
  std::size_t run(std::span<std::uint8_t> out) {
    std::size_t at = 0;
    while (at < out.size()) {
      const std::size_t count = frame((out.size() - at) / 4);
      for (std::size_t i = 0; i < count; ++i)
        for (const auto &channel : samples_) {
          out[at++] = static_cast<std::uint8_t>(channel[i] >> 8);
          out[at++] = static_cast<std::uint8_t>(channel[i]);
        }
    }
    return at_ / 8;
  }

 private:
  [[noreturn]] static void damaged() { fail("a damaged FLAC hunk"); }
  std::uint32_t bits(unsigned count) {
    if (count > in_.size() * 8 - at_) damaged();
    std::uint32_t value = 0;
    while (count) {
      const unsigned available = 8U - static_cast<unsigned>(at_ & 7U), take = std::min(count, available);
      value = value << take | ((in_[at_ >> 3U] >> (available - take)) & ((1U << take) - 1U));
      at_ += take, count -= take;
    }
    return value;
  }
  std::int32_t signed_bits(unsigned count) {
    const std::uint32_t value = bits(count);
    return static_cast<std::int32_t>(value << (32U - count)) >> (32U - count);
  }
  std::uint32_t unary() {
    std::uint32_t zeros = 0;
    while (!bits(1)) ++zeros;  // bounded by the input
    return zeros;
  }

  std::size_t frame(std::size_t room) {
    if (bits(15) != 0x7ffc) damaged();  // sync code and the reserved bit
    bits(1);                            // fixed or variable block size: only changes what the frame number counts
    const unsigned size_code = bits(4), rate_code = bits(4), assignment = bits(4), width_code = bits(3);
    if (bits(1) || (assignment != 1 && (assignment < 8 || assignment > 10)) || (width_code != 0 && width_code != 4) || rate_code == 15) damaged();
    unsigned more = 0;
    for (std::uint32_t lead = bits(8); lead & 0x80U; lead = lead << 1U & 0xffU) ++more;  // the frame number, UTF-8 style
    if (more == 1 || more > 7) damaged();
    for (unsigned i = 1; i < more; ++i)
      if (bits(2) != 2) damaged();
      else bits(6);
    std::size_t count = 0;
    if (size_code == 1) count = 192;
    else if (size_code >= 2 && size_code <= 5) count = std::size_t{576} << (size_code - 2);
    else if (size_code == 6) count = bits(8) + 1U;
    else if (size_code == 7) count = bits(16) + 1U;
    else if (size_code >= 8) count = std::size_t{256} << (size_code - 8);
    if (!count || count > room) damaged();
    if (rate_code == 12) bits(8);
    else if (rate_code == 13 || rate_code == 14) bits(16);
    bits(8);  // header CRC: the hunk CRC covers every decoded byte
    for (unsigned c = 0; c < 2; ++c) subframe(samples_[c], count, 16U + ((assignment == 8 && c == 1) || (assignment == 9 && c == 0) || (assignment == 10 && c == 1) ? 1U : 0U));
    for (std::size_t i = 0; i < count; ++i) {
      std::int32_t &a = samples_[0][i], &b = samples_[1][i];
      if (assignment == 8) b = a - b;
      else if (assignment == 9) a += b;
      else if (assignment == 10) {
        const std::int32_t mid = a * 2 + (b & 1), side = b;
        a = (mid + side) >> 1;
        b = (mid - side) >> 1;
      }
    }
    at_ = (at_ + 7U) & ~std::size_t{7};
    bits(16);  // frame CRC
    return count;
  }

  void subframe(std::vector<std::int32_t> &out, std::size_t count, unsigned width) {
    out.assign(count, 0);
    if (bits(1)) damaged();
    const unsigned type = bits(6);
    unsigned wasted = 0;
    if (bits(1)) wasted = unary() + 1;
    if (wasted >= width) damaged();
    width -= wasted;
    if (type == 0) std::fill(out.begin(), out.end(), signed_bits(width));
    else if (type == 1) for (auto &sample : out) sample = signed_bits(width);
    else if (type >= 8 && type <= 12) {
      static constexpr std::array<std::array<std::int32_t, 4>, 5> fixed{{{}, {1}, {2, -1}, {3, -3, 1}, {4, -6, 4, -1}}};
      const unsigned order = type - 8;
      warm(out, order, width);
      residual(out, order);
      predict(out, std::span(fixed[order]).first(order), 0);
    } else if (type >= 32) {
      const unsigned order = type - 31;
      warm(out, order, width);
      const unsigned precision = bits(4) + 1;
      const std::int32_t shift = signed_bits(5);
      if (precision == 16 || shift < 0) damaged();
      std::array<std::int32_t, 32> coefficients{};
      for (unsigned i = 0; i < order; ++i) coefficients[i] = signed_bits(precision);
      residual(out, order);
      predict(out, std::span(coefficients).first(order), static_cast<unsigned>(shift));
    } else damaged();
    for (auto &sample : out) sample = static_cast<std::int32_t>(static_cast<std::uint32_t>(sample) << wasted);
  }
  void warm(std::vector<std::int32_t> &out, unsigned order, unsigned width) {
    if (order > out.size()) damaged();
    for (unsigned i = 0; i < order; ++i) out[i] = signed_bits(width);
  }
  void residual(std::vector<std::int32_t> &out, unsigned order) {
    const unsigned method = bits(2), partitions = 1U << bits(4), parameter_bits = method ? 5U : 4U;
    if (method > 1 || out.size() % partitions || out.size() / partitions < order) damaged();
    std::size_t at = order;
    for (unsigned p = 0; p < partitions; ++p) {
      const std::size_t end = out.size() / partitions * (p + 1);
      const unsigned parameter = bits(parameter_bits);
      if (parameter == (1U << parameter_bits) - 1U) {
        const unsigned width = bits(5);
        for (; at < end; ++at) out[at] = width ? signed_bits(width) : 0;
      } else {
        for (; at < end; ++at) {
          const std::uint32_t high = unary(), value = high << parameter | bits(parameter);
          out[at] = static_cast<std::int32_t>(value >> 1U) ^ -static_cast<std::int32_t>(value & 1U);
        }
      }
    }
  }
  static void predict(std::vector<std::int32_t> &out, std::span<const std::int32_t> coefficients, unsigned shift) {
    for (std::size_t i = coefficients.size(); i < out.size(); ++i) {
      std::int64_t sum = 0;
      for (std::size_t k = 0; k < coefficients.size(); ++k) sum += std::int64_t{coefficients[k]} * out[i - k - 1];
      out[i] = static_cast<std::int32_t>(static_cast<std::uint32_t>(static_cast<std::uint64_t>(sum >> shift)) + static_cast<std::uint32_t>(out[i]));
    }
  }

  View in_;
  std::size_t at_ = 0;
  std::array<std::vector<std::int32_t>, 2> samples_;
};

struct Hunk {
  std::uint8_t codec{};  // 0-3 a compressor, 4 stored, 5 a copy of hunk `offset`
  std::uint32_t length{};
  std::uint64_t offset{};
  std::uint16_t crc{};
  bool checked{};
};

class Chd {
 public:
  explicit Chd(const std::filesystem::path &path) : file_(path, std::ios::binary | std::ios::ate) {
    if (!file_) fail("the CHD cannot be read");
    size_ = static_cast<std::uint64_t>(file_.tellg());
    const Bytes header = read(0, 124);
    if (!std::equal(header.begin(), header.begin() + 8, "MComprHD")) fail("not a CHD file");
    if (be(header, 12, 4) != 5 || be(header, 8, 4) != 124) fail("an unsupported CHD version (this product reads version 5)");
    for (unsigned i = 0; i < 4; ++i) codecs_[i] = static_cast<std::uint32_t>(be(header, 16 + 4 * i, 4));
    const std::uint64_t logical = be(header, 32, 8), map = be(header, 40, 8), metadata = be(header, 48, 8);
    hunk_bytes_ = static_cast<std::uint32_t>(be(header, 56, 4));
    if (be(header, 60, 4) != kFrameBytes || !hunk_bytes_ || hunk_bytes_ % kFrameBytes || hunk_bytes_ > kMaxHunkBytes) fail("not a CD-ROM CHD");
    if (std::any_of(header.begin() + 104, header.end(), [](std::uint8_t b) { return b != 0; })) fail("a CHD that needs a parent image is not supported");
    if (!logical || logical > std::uint64_t{kMaxFrames} * kFrameBytes) fail("an invalid CHD size");
    const auto count = static_cast<std::uint32_t>((logical + hunk_bytes_ - 1) / hunk_bytes_);
    codecs_[0] ? compressed_map(map, count) : stored_map(map, count);
    read_tracks(metadata);
    static constexpr char kHex[] = "0123456789abcdef";
    for (std::size_t i = 84; i < 104; ++i) sha1 += kHex[header[i] >> 4U], sha1 += kHex[header[i] & 15U];
  }

  std::vector<ChdTrack> tracks;
  bool gd = false;  // a GD-ROM: frames include the padding after a track
  std::string sha1;  // of the data and metadata, as the header records it

  // One 2448-byte frame (2352 bytes of sector, then subcode).
  View frame(std::uint32_t index) {
    const std::uint32_t per = hunk_bytes_ / kFrameBytes, wanted = index / per;
    if (wanted >= hunks_.size()) fail("a track lies outside the CHD");
    if (!loaded_ || current_ != wanted) load(wanted);
    return View(hunk_).subspan(std::size_t{index % per} * kFrameBytes, kFrameBytes);
  }

 private:
  Bytes read(std::uint64_t offset, std::uint64_t length) {
    if (offset > size_ || length > size_ - offset) fail("a truncated CHD");
    Bytes data(static_cast<std::size_t>(length));
    file_.clear();
    if (!file_.seekg(static_cast<std::streamoff>(offset)).read(reinterpret_cast<char *>(data.data()), static_cast<std::streamsize>(length))) fail("the CHD cannot be read");
    return data;
  }

  void stored_map(std::uint64_t at, std::uint32_t count) {
    const Bytes map = read(at, std::uint64_t{count} * 4);
    for (std::uint32_t i = 0; i < count; ++i) hunks_.push_back({4, hunk_bytes_, be(map, std::size_t{i} * 4, 4) * hunk_bytes_, 0, false});
  }

  void compressed_map(std::uint64_t at, std::uint32_t count) {
    const Bytes head = read(at, 16);
    const auto length = static_cast<std::uint32_t>(be(head, 0, 4));
    if (length > kMaxMapBytes) fail("an invalid CHD map");
    std::uint64_t offset = be(head, 4, 6);
    const unsigned length_bits = head[12], self_bits = head[13];
    if (length_bits > 32 || self_bits > 32) fail("an invalid CHD map");
    const Bytes data = read(at + 16, length);
    Bits bits(data);
    const MapCode code(bits);
    std::vector<std::uint8_t> kinds;
    std::uint8_t last = 0;
    while (kinds.size() < count) {
      const unsigned symbol = code.read(bits);
      std::uint32_t repeat = 1;
      if (symbol == 7) repeat = 3 + code.read(bits);
      else if (symbol == 8) {
        repeat = 19 + (code.read(bits) << 4U);
        repeat += code.read(bits);
      } else last = static_cast<std::uint8_t>(symbol);
      if (repeat > count - kinds.size()) fail("an invalid CHD map");
      kinds.insert(kinds.end(), repeat, last);
    }
    std::uint32_t self = 0;
    for (std::uint8_t kind : kinds) {
      if (kind <= 4) {
        Hunk h{kind, kind == 4 ? hunk_bytes_ : bits.read(length_bits), offset, 0, true};
        h.crc = static_cast<std::uint16_t>(bits.read(16));
        offset += h.length;
        hunks_.push_back(h);
      } else if (kind == 5 || kind == 9 || kind == 10) {
        self = kind == 5 ? bits.read(self_bits) : kind == 10 ? self + 1 : self;
        if (self >= hunks_.size()) fail("an invalid CHD map");
        hunks_.push_back(hunks_[self]);  // earlier entries are already resolved
      } else fail("a CHD that needs a parent image is not supported");
    }
  }

  void read_tracks(std::uint64_t at) {
    std::uint32_t first = 0;
    for (unsigned entries = 0; at; ++entries) {
      if (entries == 256) fail("invalid CHD metadata");
      const Bytes head = read(at, 16);
      const auto kind = static_cast<std::uint32_t>(be(head, 0, 4));
      const auto length = static_cast<std::uint32_t>(be(head, 5, 3));
      if (kind == tag("CHT2") || kind == tag("CHTR") || kind == tag("CHGD")) {
        if (!tracks.empty() && gd != (kind == tag("CHGD"))) fail("invalid CHD metadata");
        gd = kind == tag("CHGD");
        if (length > 512) fail("invalid CHD metadata");
        const Bytes raw = read(at + 16, length);
        const std::string text(raw.begin(), raw.end());
        ChdTrack track;
        track.number = number(text, "TRACK:");
        track.frames = number(text, "FRAMES:");
        track.type = field(text, "TYPE:");
        track.first = first;
        if (gd && (track.pad = number(text, "PAD:")) >= track.frames) fail("invalid CHD track metadata");
        if (text.find(" PREGAP:") != std::string::npos) {
          track.pregap = number(text, "PREGAP:");
          track.pregap_stored = text.find(" PGTYPE:V") != std::string::npos;
          if (track.pregap > kMaxFrames || (track.pregap_stored && track.pregap >= track.frames)) fail("invalid CHD track metadata");
        }
        if (track.number != tracks.size() + 1 || track.number > 99 || !track.frames || track.frames > kMaxFrames) fail("invalid CHD track metadata");
        first += (track.frames + 3) & ~3U;  // tracks are padded to four frames
        tracks.push_back(std::move(track));
      }
      at = be(head, 8, 8);
    }
    if (tracks.empty()) fail("the CHD describes no CD tracks");
  }
  static std::string field(const std::string &text, std::string_view key) {
    std::size_t at = 0;
    while ((at = text.find(key, at)) != std::string::npos && at && text[at - 1] != ' ') ++at;  // "TYPE:" is also the end of "SUBTYPE:"
    if (at == std::string::npos) fail("invalid CHD track metadata");
    at += key.size();
    std::size_t end = at;
    while (end < text.size() && text[end] != ' ' && text[end] != '\0') ++end;
    return text.substr(at, end - at);
  }
  static std::uint32_t number(const std::string &text, std::string_view key) {
    const std::string value = field(text, key);
    std::uint32_t result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (parsed.ec != std::errc{} || parsed.ptr != value.data() + value.size()) fail("invalid CHD track metadata");
    return result;
  }

  void load(std::uint32_t index) {
    const Hunk &h = hunks_[index];
    loaded_ = false;
    const Bytes in = read(h.offset, h.length);
    if (h.codec == 4) hunk_ = in;
    else {
      const std::uint32_t codec = codecs_[h.codec];
      if (codec != tag("cdzl") && codec != tag("cdlz") && codec != tag("cdfl")) fail(codec == tag("cdzs") ? "a CHD compressed with Zstandard is not supported" : "a CHD with an unknown compressor");
      const std::uint32_t frames = hunk_bytes_ / kFrameBytes;
      Bytes sectors(std::size_t{frames} * kSectorBytes), subcode;
      std::size_t end = 0;       // where the subcode starts
      View flags;                // one bit a frame whose sync and error correction were removed
      if (codec == tag("cdfl")) end = Flac(in).run(sectors);
      else {
        const std::uint32_t flag_bytes = (frames + 7) / 8, width = hunk_bytes_ < 65536 ? 2 : 3;
        const auto base = static_cast<std::uint32_t>(be(in, flag_bytes, width));
        const std::uint32_t start = flag_bytes + width;
        if (base > in.size() - start) fail("a damaged CHD hunk");
        const View body = View(in).subspan(start, base);
        flags = View(in).first(flag_bytes);
        end = std::size_t{start} + base;
        if (codec == tag("cdlz")) Lzma(body, sectors).run();
        else if (Bytes plain; patch::detail::inflate_raw(body, sectors.size(), plain)) sectors = std::move(plain);
        else fail("a damaged CHD hunk");
      }
      if (!patch::detail::inflate_raw(View(in).subspan(end), std::size_t{frames} * kSubcodeBytes, subcode)) fail("a damaged CHD hunk");
      hunk_.assign(hunk_bytes_, 0);
      for (std::uint32_t i = 0; i < frames; ++i) {
        std::uint8_t *out = hunk_.data() + std::size_t{i} * kFrameBytes;
        std::copy_n(sectors.begin() + static_cast<std::ptrdiff_t>(i) * kSectorBytes, kSectorBytes, out);
        std::copy_n(subcode.begin() + static_cast<std::ptrdiff_t>(i) * kSubcodeBytes, kSubcodeBytes, out + kSectorBytes);
        if (!flags.empty() && (flags[i / 8] & (1U << (i % 8)))) restore_sync_and_ecc(out);
      }
    }
    if (h.checked && crc16(hunk_) != h.crc) fail("a damaged CHD hunk");
    loaded_ = true;
    current_ = index;
  }

  std::ifstream file_;
  std::uint64_t size_ = 0;
  std::array<std::uint32_t, 4> codecs_{};
  std::uint32_t hunk_bytes_ = 0;
  std::vector<Hunk> hunks_;
  Bytes hunk_;
  std::uint32_t current_ = 0;
  bool loaded_ = false;
};

}  // namespace

ChdResult read_chd_tracks(const std::filesystem::path &path) {
  try {
    Chd chd(path);
    return {chd.tracks, {}, chd.gd};
  } catch (const Failure &f) {
    return {{}, f.text, false};
  }
}

ChdResult read_chd_data_track(const std::filesystem::path &path, const std::function<bool(std::span<const std::uint8_t>)> &sink) {
  try {
    Chd chd(path);
    if (chd.gd) fail("a GD-ROM image is not a CD-ROM");
    const ChdTrack &track = chd.tracks.front();
    // A cooked frame holds its user data first; a raw one after sync and header.
    std::size_t offset = 0;
    if (track.type == "MODE1_RAW") offset = 16;
    else if (track.type != "MODE1") fail("track 1 of the CHD is not Mode 1 data");
    for (std::uint32_t i = 0; i < track.frames; ++i)
      if (!sink(chd.frame(track.first + i).subspan(offset, 2048))) fail("reading the CHD was stopped");
    return {chd.tracks, {}, false};
  } catch (const Failure &f) {
    return {{}, f.text, false};
  }
}

struct ChdSectors::State {
  std::optional<Chd> chd;
  std::string error;
};
ChdSectors::ChdSectors(const std::filesystem::path &path) : state_(std::make_unique<State>()) {
  try {
    state_->chd.emplace(path);
  } catch (const Failure &f) {
    state_->error = f.text;
  }
}
ChdSectors::ChdSectors(ChdSectors &&) noexcept = default;
ChdSectors::~ChdSectors() = default;

std::string ChdSectors::read(std::uint32_t first, std::uint32_t count, const std::function<bool(std::span<const std::uint8_t>)> &sink) {
  if (!state_->chd) return state_->error;
  try {
    if (count > kMaxFrames || first > kMaxFrames) fail("a track lies outside the CHD");
    for (std::uint32_t i = 0; i < count; ++i)
      if (!sink(state_->chd->frame(first + i).first(kSectorBytes))) fail("reading the CHD was stopped");
    return {};
  } catch (const Failure &f) {
    return f.text;
  }
}

namespace {

// Writes one image beside its CUE. Names are plain file names inside `directory`.
void write_disc(Chd &chd, const std::filesystem::path &directory, const std::string &stem) {
  const auto file_name = [&](std::string_view suffix) { return std::filesystem::path(std::u8string(stem.begin(), stem.end()) + std::u8string(suffix.begin(), suffix.end())); };
  bool cooked = false, raw = false;
  for (const ChdTrack &t : chd.tracks) {
    if (t.type == "MODE1") cooked = true;
    else if (t.type == "MODE1_RAW" || t.type == "AUDIO" || (t.type == "MODE2_RAW" && t.number > 1)) raw = true;
    else fail("track " + std::to_string(t.number) + " of the CHD has a mode this product does not read (" + t.type.substr(0, 16) + ")");
  }
  // One BIN, as a single-file dump has it. A cooked (2048-byte) data track cannot share a file with 2352-byte tracks.
  const bool split = cooked && raw;
  std::string cue;
  std::ofstream out;
  std::uint32_t sectors = 0;  // frames written to the open file
  std::string open_name;
  const auto time = [](std::uint32_t f) {
    char text[16];
    std::snprintf(text, sizeof text, "%02u:%02u:%02u", static_cast<unsigned>(f / 4500), static_cast<unsigned>(f / 75 % 60), static_cast<unsigned>(f % 75));
    return std::string(text);
  };
  std::vector<std::uint8_t> swapped(kSectorBytes);
  for (const ChdTrack &t : chd.tracks) {
    const std::string name = stem + (split && t.type != "MODE1" ? " (tracks).bin" : ".bin");
    if (name != open_name) {
      if (out.is_open()) {
        out.close();
        if (!out) fail("the unpacked disc cannot be written");
      }
      out.open(directory / file_name(name.substr(stem.size())), std::ios::binary | std::ios::trunc);
      if (!out) fail("the unpacked disc cannot be written");
      cue += "FILE \"" + name + "\" BINARY\n";
      open_name = name;
      sectors = 0;
    }
    const bool audio = t.type == "AUDIO";
    const std::size_t width = t.type == "MODE1" ? 2048 : kSectorBytes;
    char number[8];
    std::snprintf(number, sizeof number, "%02u", t.number);
    cue += "  TRACK " + std::string(number) + (audio ? " AUDIO" : t.type == "MODE1" ? " MODE1/2048" : t.type == "MODE1_RAW" ? " MODE1/2352" : " MODE2/2352") + "\n";
    if (t.pregap && !t.pregap_stored) cue += "    PREGAP " + time(t.pregap) + "\n";
    if (t.pregap && t.pregap_stored) cue += "    INDEX 00 " + time(sectors) + "\n";
    cue += "    INDEX 01 " + time(sectors + (t.pregap_stored ? t.pregap : 0)) + "\n";
    for (std::uint32_t i = 0; i < t.frames; ++i) {
      View sector = chd.frame(t.first + i).first(width);
      if (audio) {  // big-endian samples in a CHD, little-endian in a BIN
        for (std::size_t b = 0; b + 1 < width; b += 2) swapped[b] = sector[b + 1], swapped[b + 1] = sector[b];
        sector = View(swapped).first(width);
      }
      if (!out.write(reinterpret_cast<const char *>(sector.data()), static_cast<std::streamsize>(sector.size()))) fail("the unpacked disc cannot be written");
    }
    sectors += t.frames;
  }
  out.close();
  if (!out) fail("the unpacked disc cannot be written");
  std::ofstream sheet(directory / file_name(".cue"), std::ios::binary | std::ios::trunc);
  sheet << cue;
  sheet.close();
  if (!sheet) fail("the unpacked disc cannot be written");
}

}  // namespace

bool is_chd(const std::filesystem::path &path) {
  const std::u8string ext = path.extension().u8string();
  return ext.size() == 4 && ext[0] == u8'.' && (ext[1] | 32) == 'c' && (ext[2] | 32) == 'h' && (ext[3] | 32) == 'd';
}

std::filesystem::path default_disc_cache() {
  const auto env = [](const char *name) -> std::filesystem::path {
#ifdef _WIN32
    const std::wstring wide(name, name + std::strlen(name));
    const wchar_t *value = _wgetenv(wide.c_str());
#else
    const char *value = std::getenv(name);
#endif
    return value != nullptr && *value != 0 ? std::filesystem::path(value) : std::filesystem::path();
  };
  if (auto set = env("SEGARECOMP_DISC_CACHE"); !set.empty()) return set;
#ifdef _WIN32
  if (auto local = env("LOCALAPPDATA"); !local.empty()) return local / "Segarecomp" / "discs";
#else
  if (auto xdg = env("XDG_CACHE_HOME"); !xdg.empty()) return xdg / "segarecomp" / "discs";
  if (auto home = env("HOME"); !home.empty()) return home / ".cache" / "segarecomp" / "discs";
#endif
  return {};
}

ChdUnpacked unpack_chd(const std::filesystem::path &path, const std::filesystem::path &cache) {
  try {
    Chd chd(path);
    if (chd.gd) fail("a GD-ROM image is not a CD-ROM");
    const std::u8string stem8 = path.stem().u8string();
    const std::string stem(stem8.begin(), stem8.end());
    if (stem.empty() || stem.size() > 200 || stem.find_first_of("\"\\:") != std::string::npos ||
        std::any_of(stem.begin(), stem.end(), [](char c) { return static_cast<unsigned char>(c) < 0x20; }))
      fail("the CHD file name cannot name the unpacked disc");
    // The header's digest of the data and metadata names the folder; the file name is part of the disc identity.
    const std::filesystem::path home = cache / chd.sha1 ;
    const std::filesystem::path directory = home / path.stem(), cue = directory / std::filesystem::path(stem8 + u8".cue");
    std::error_code ec;
    if (std::filesystem::is_regular_file(cue, ec)) return {cue, {}};  // published whole, by the rename below
    std::filesystem::create_directories(home, ec);
    if (ec) fail("the disc cache cannot be created");
    const std::filesystem::path partial = home / std::filesystem::path(stem8 + u8".partial-" + std::filesystem::path(std::to_string(std::random_device{}())).u8string());
    if (!std::filesystem::create_directory(partial, ec) || ec) fail("the disc cache cannot be written");
    try {
      write_disc(chd, partial, stem);
    } catch (...) {
      std::filesystem::remove_all(partial, ec);
      throw;
    }
    std::filesystem::rename(partial, directory, ec);
    if (ec) {  // another process published it first
      std::filesystem::remove_all(partial, ec);
      if (!std::filesystem::is_regular_file(cue, ec)) fail("the unpacked disc cannot be published");
    }
    return {cue, {}};
  } catch (const Failure &f) {
    return {{}, f.text};
  }
}

}  // namespace segarecomp
