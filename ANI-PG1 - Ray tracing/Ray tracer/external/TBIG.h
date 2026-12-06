/*!**************************************************************************
\file    TBIG.h
\author  Michal Havlicek, Jiri Filip, Radomir Vavra
\original, v2.36, 2017

\author Josef Jech + Claude
\version 3.0 edited for C++23

  BIG data format for multiple image sequences (read-only):
   - fast loading of the whole data chunk to memory, or on-demand
     reading from disk when the data exceeds the memory limit
   - application: BTF data (UTIA BTF), dynamic textures

  Changes against v2.36:
   - RAII (no malloc/free, no FILE*), movable, non-copyable
   - errors are reported by std::runtime_error, warnings/notes are kept
     in a diagnostics list
   - chunk reader is order independent and always jumps to the next chunk
     by its size (robust against padding and unknown chunks)
   - own half -> float conversion (no half.h), no lodepng/TAlloc needed
   - get_pixel(): bounds checked, one read per pixel (was 3 seeks+reads),
     fixed mixed-type layout (x, y and tile were ignored)
   - saving (save/saveTXT) is not part of this version
******************************************************************************/

#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "../src/math/vec3.h"

class TBIG {
public:
  enum class DataType : std::int64_t {
    Unknown = -2,
    Mixed = -1,
    Half = 2,
    Float = 4
  };

  enum class ColorSpace : std::int64_t {
    Unknown = -1,
    sRGB = 1,
    RGB = 2,
    XYZ = 3
  };

  enum class Severity : std::uint8_t { Warning, Note };

  struct Diagnostic {
    Severity severity;
    std::string text;
  };

  TBIG() = default;

  /// Loads the file, throws std::runtime_error on failure.
  explicit TBIG(const std::filesystem::path &file, bool useMem = true,
                std::int64_t memLimit = -1);

  TBIG(const TBIG &) = delete;
  TBIG &operator=(const TBIG &) = delete;
  TBIG(TBIG &&) noexcept = default;
  TBIG &operator=(TBIG &&) noexcept = default;
  ~TBIG() = default;

  /*! Load a BIG file.
  Throws std::runtime_error on error;
  *this stays unchanged then.
  file: path to the
  .big file useMem: true  - read the data chunk to memory (thread safe
  afterwards) false - seek in the file for each pixel (slow, guarded by a mutex)
                    memLimit: max data size [bytes] to be loaded to memory,
                    <0 = unlimited (bigger data, or a failed allocation, falls
  back to disk reading)
                    */
  void load(const std::filesystem::path &file, bool useMem = true,
            std::int64_t memLimit = -1);

  /// Print loaded file information and collected warnings/notes.
  void report() const;

  /*! RGB of one pixel (values converted to float). Returns {0,0,0} if the
      indices are out of range or the file is not loaded.
      tile:  image tile (0 .. tiles-1)
      y, x:  row / column
      which: image index (order of saving), e.g. the (illumination, view) pair
     of a BTF */
  [[nodiscard]] vec3 get_pixel(int tile, int y, int x,
                               int which) const noexcept;

  /*! Angles of the image `which`, 12 values:
      [0..3] ideal, [4..7] real, [8..11] device; each {theta_i, phi_i, theta_v,
     phi_v}. Missing sets are zeros. */
  [[nodiscard]] std::array<float, 12> get_angles(int which) const noexcept;

  /// Raw bytes of one image tile (half or float, interleaved channels).
  /// Empty when the data are read from disk. Handy for bulk conversion/upload.
  [[nodiscard]] std::span<const std::byte>
  get_image_bytes(int which, int tile = 0) const noexcept;

  /// Element size [bytes] of the image `which` (2 = half, 4 = float, 0 =
  /// invalid).
  [[nodiscard]] std::size_t get_element_size(int which) const noexcept;

  [[nodiscard]] bool isLoaded() const noexcept { return _isLoaded; }
  [[nodiscard]] bool isInMemory() const noexcept { return _data != nullptr; }

  [[nodiscard]] const std::filesystem::path &get_path() const noexcept {
    return _filePath;
  }
  [[nodiscard]] const std::string &get_name() const noexcept { return _name; }
  [[nodiscard]] const std::string &get_text() const noexcept { return _text; }
  [[nodiscard]] const std::string &get_xml() const noexcept { return _xml; }
  [[nodiscard]] std::string_view get_space() const noexcept;
  [[nodiscard]] std::string_view get_type() const noexcept;
  [[nodiscard]] DataType get_data_type() const noexcept { return _type; }
  [[nodiscard]] ColorSpace get_color_space() const noexcept { return _space; }

  [[nodiscard]] std::int64_t get_width() const noexcept { return _width; }
  [[nodiscard]] std::int64_t get_height() const noexcept { return _height; }
  [[nodiscard]] std::int64_t get_images() const noexcept { return _images; }
  [[nodiscard]] std::int64_t get_spectra() const noexcept { return _spectra; }
  [[nodiscard]] std::int64_t get_tiles() const noexcept { return _tiles; }
  [[nodiscard]] float get_dpi() const noexcept { return _dpi; }
  [[nodiscard]] float get_ppmm() const noexcept { return _ppmm; }

  [[nodiscard]] std::span<const Diagnostic> get_messages() const noexcept {
    return _diagnostics;
  }
  [[nodiscard]] int get_warnings() const noexcept;
  [[nodiscard]] int get_notes() const noexcept;

  /// IEEE 754 binary16 -> binary32 (exact, incl. subnormals, inf, NaN).
  [[nodiscard]] static constexpr float halfToFloat(std::uint16_t h) noexcept {
    const std::uint32_t sign = static_cast<std::uint32_t>(h & 0x8000u) << 16;
    std::uint32_t exp = (h >> 10) & 0x1Fu;
    std::uint32_t man = h & 0x3FFu;
    std::uint32_t bits;

    if (exp == 0) {
      if (man == 0) {
        bits = sign; // +-0
      } else {       // subnormal -> normalize
        exp = 127 - 15 + 1;
        while ((man & 0x400u) == 0) {
          man <<= 1;
          --exp;
        }
        man &= 0x3FFu;
        bits = sign | (exp << 23) | (man << 13);
      }
    } else if (exp == 31) {
      bits = sign | 0x7F800000u | (man << 13); // inf / NaN
    } else {
      bits = sign | ((exp + 112u) << 23) | (man << 13);
    }
    return std::bit_cast<float>(bits);
  }

private:
  struct Stream {
    std::ifstream file;
    std::mutex mutex;
  };

  void loadImpl(const std::filesystem::path &file, bool useMem,
                std::int64_t memLimit);
  void finalize(const std::filesystem::path &file, std::int64_t dataOffset,
                std::int64_t dataSize, bool useMem, std::int64_t memLimit);

  [[nodiscard]] std::int64_t imageOffset(int which) const noexcept;
  [[nodiscard]] bool readBytes(std::int64_t offset,
                               std::span<std::byte> out) const noexcept;

  void warning(std::string text) {
    _diagnostics.push_back({Severity::Warning, std::move(text)});
  }
  void note(std::string text) {
    _diagnostics.push_back({Severity::Note, std::move(text)});
  }

  // Data access
  std::unique_ptr<std::byte[]> _data; // whole data chunk (memory mode)
  std::unique_ptr<Stream> _stream;    // file handle (disk mode)
  std::int64_t _dataOffset = 0;       // data chunk position in the file
  std::int64_t _dataSize = 0;         // data chunk size [bytes]

  // Layout
  std::vector<std::uint8_t> _map;    // per image element size (mixed type only)
  std::vector<std::int64_t> _begins; // per image byte offset (mixed type only)
  std::int64_t _imageBytes =
      0; // bytes of one image incl. all tiles (uniform type)
  std::size_t _elemSize = 0; // 2 / 4 (uniform type)

  // Header
  DataType _type = DataType::Unknown;
  ColorSpace _space = ColorSpace::Unknown;
  std::int64_t _width = 0;
  std::int64_t _height = 0;
  std::int64_t _images = 0;
  std::int64_t _spectra = 0;
  std::int64_t _tiles = 1;
  float _dpi = 0.0f;
  float _ppmm = 0.0f;

  std::vector<float> _anglesIdeal;
  std::vector<float> _anglesReal;
  std::vector<float> _anglesDevice;

  std::filesystem::path _filePath;
  std::string _name;
  std::string _text;
  std::string _xml;
  std::vector<Diagnostic> _diagnostics;
  bool _isLoaded = false;
};
