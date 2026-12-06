/*!**************************************************************************
\file    TBIG.cpp
\author  Michal Havlicek, Jiri Filip, Radomir Vavra (original, v2.36, 2017)
\version 3.0 (C++23)

  BIG data format reader, see TBIG.h.

  File layout: sequence of chunks  [int64 id][int64 size][size bytes payload]
  (little endian, payload padded to a multiple of 8 bytes by the writer).

    1 width     2 height   3 spectra   4 images   5 type (-1 mixed / 2 half / 4
float) 6 data      7 map (1 byte per image: element size, mixed type only) 8
colour space   9 ppmm   10 dpi   20 tiles 14 angles ideal  15 angles real  16
angles device  (4 floats per image) 17 text   18 name   19 xml
******************************************************************************/


#include <algorithm>
#include <bit>
#include <cassert>
#include <cstring>
#include <format>
#include <new>
#include <print>
#include <stdexcept>
#include <system_error>

#include "TBIG.h"

namespace {

static_assert(std::endian::native == std::endian::little,
              "BIG files are little-endian");

enum ChunkId : std::int64_t {
  kWidth = 1,
  kHeight = 2,
  kSpectra = 3,
  kImages = 4,
  kType = 5,
  kData = 6,
  kMap = 7,
  kSpace = 8,
  kPpmm = 9,
  kDpi = 10,
  kAnglesIdeal = 14,
  kAnglesReal = 15,
  kAnglesDevice = 16,
  kText = 17,
  kName = 18,
  kXml = 19,
  kTiles = 20
};

[[noreturn]] void fail(const std::filesystem::path &file,
                       const std::string &what) {
  throw std::runtime_error(
      std::format("TBIG::load: {} ('{}')", what, file.string()));
}

void requireSize(const std::filesystem::path &file, std::int64_t size,
                 std::int64_t minBytes, const char *what) {
  if (size < minBytes)
    fail(file, std::format("chunk '{}' is too short ({} < {} bytes)", what,
                           size, minBytes));
}

template <class T>
T readValue(std::ifstream &in, const std::filesystem::path &file,
            const char *what) {
  T v{};
  if (!in.read(reinterpret_cast<char *>(&v), sizeof(T)))
    fail(file, std::format("could not read {}", what));
  return v;
}

std::int64_t readPositive(std::ifstream &in, const std::filesystem::path &file,
                          std::int64_t size, const char *what) {
  requireSize(file, size, 8, what);
  const auto v = readValue<std::int64_t>(in, file, what);
  if (v < 1)
    fail(file, std::format("non positive {} ({})", what, v));
  return v;
}

std::string readString(std::ifstream &in, const std::filesystem::path &file,
                       std::int64_t size, const char *what) {
  if (size < 1)
    fail(file, std::format("non positive {} length", what));
  std::string s(static_cast<std::size_t>(size), '\0');
  if (!in.read(s.data(), size))
    fail(file, std::format("unable to load {}", what));
  s.resize(s.find('\0') == std::string::npos
               ? s.size()
               : s.find('\0')); // drop writer's padding
  return s;
}

std::vector<float> readFloats(std::ifstream &in,
                              const std::filesystem::path &file,
                              std::int64_t size, const char *what) {
  std::vector<float> v(static_cast<std::size_t>(size) / sizeof(float));
  if (!in.read(reinterpret_cast<char *>(v.data()),
               static_cast<std::streamsize>(v.size() * sizeof(float))))
    fail(file, std::format("unable to load {}", what));
  return v;
}

std::int64_t mulChecked(const std::filesystem::path &file, std::int64_t a,
                        std::int64_t b) {
  if (a != 0 && b > INT64_MAX / a)
    fail(file, "data dimensions overflow");
  return a * b;
}

std::int64_t addChecked(const std::filesystem::path &file, std::int64_t a,
                        std::int64_t b) {
  if (b > INT64_MAX - a)
    fail(file, "data dimensions overflow");
  return a + b;
}
} // namespace

//=====================================================================================
// public
//=====================================================================================

TBIG::TBIG(const std::filesystem::path &file, bool useMem,
           std::int64_t memLimit) {
  load(file, useMem, memLimit);
}

void TBIG::load(const std::filesystem::path &file, bool useMem,
                std::int64_t memLimit) {
  TBIG loaded; // strong guarantee: *this changes only on success
  loaded.loadImpl(file, useMem, memLimit);
  loaded._isLoaded = true;
  *this = std::move(loaded);
}

vec3 TBIG::get_pixel(int tile, int y, int x, int which) const noexcept {
  // Unsigned compare also rejects negative indices.
  if (!_isLoaded ||
      static_cast<std::uint64_t>(which) >=
          static_cast<std::uint64_t>(_images) ||
      static_cast<std::uint64_t>(tile) >= static_cast<std::uint64_t>(_tiles) ||
      static_cast<std::uint64_t>(y) >= static_cast<std::uint64_t>(_height) ||
      static_cast<std::uint64_t>(x) >= static_cast<std::uint64_t>(_width)) {
    assert(false && "TBIG::get_pixel: index out of range");
    return vec3(0.0f);
  }

  const std::size_t elem = get_element_size(which);
  const std::int64_t pixel =
      (static_cast<std::int64_t>(tile) * _height + y) * _width + x;
  const std::int64_t offset =
      imageOffset(which) + pixel * _spectra * static_cast<std::int64_t>(elem);

  // Only RGB is used; a single-channel file is returned as grey.
  const std::size_t channels = _spectra >= 3 ? 3 : 1;

  std::array<std::byte, 3 * sizeof(float)> raw;
  if (!readBytes(offset, std::span<std::byte>(raw.data(), channels * elem)))
    return vec3(0.0f);

  vec3 rgb;
  for (int c = 0; c < static_cast<int>(channels); ++c) {
    if (elem == 2) {
      std::uint16_t h;
      std::memcpy(&h, raw.data() + c * 2, 2);
      rgb[c] = halfToFloat(h);
    } else {
      std::memcpy(&rgb[c], raw.data() + c * 4, 4);
    }
  }
  if (channels == 1)
    rgb[1] = rgb[2] = rgb[0];
  return rgb;
}

std::array<float, 12> TBIG::get_angles(int which) const noexcept {
  std::array<float, 12> angles{};
  if (static_cast<std::uint64_t>(which) >= static_cast<std::uint64_t>(_images))
    return angles;

  const std::size_t base = 4 * static_cast<std::size_t>(which);
  for (std::size_t i = 0; i < 4; ++i) {
    if (!_anglesIdeal.empty())
      angles[i] = _anglesIdeal[base + i];
    if (!_anglesReal.empty())
      angles[i + 4] = _anglesReal[base + i];
    if (!_anglesDevice.empty())
      angles[i + 8] = _anglesDevice[base + i];
  }
  return angles;
}

std::span<const std::byte> TBIG::get_image_bytes(int which,
                                                 int tile) const noexcept {
  if (!_data || !_isLoaded ||
      static_cast<std::uint64_t>(which) >=
          static_cast<std::uint64_t>(_images) ||
      static_cast<std::uint64_t>(tile) >= static_cast<std::uint64_t>(_tiles))
    return {};

  const std::int64_t tileBytes =
      _height * _width * _spectra *
      static_cast<std::int64_t>(get_element_size(which));
  return {_data.get() + imageOffset(which) + tile * tileBytes,
          static_cast<std::size_t>(tileBytes)};
}

std::size_t TBIG::get_element_size(int which) const noexcept {
  if (static_cast<std::uint64_t>(which) >= static_cast<std::uint64_t>(_images))
    return 0;
  return _type == DataType::Mixed ? _map[static_cast<std::size_t>(which)]
                                  : _elemSize;
}

std::string_view TBIG::get_space() const noexcept {
  switch (_space) {
  case ColorSpace::Unknown:
    return "unknown color space";
  case ColorSpace::sRGB:
    return "sRGB";
  case ColorSpace::RGB:
    return "RGB";
  case ColorSpace::XYZ:
    return "XYZ";
  }
  return "unsupported or unknown data";
}

std::string_view TBIG::get_type() const noexcept {
  switch (_type) {
  case DataType::Mixed:
    return "mixed";
  case DataType::Half:
    return "half-float";
  case DataType::Float:
    return "full-float";
  case DataType::Unknown:
    break;
  }
  return "unsupported or unknown data type";
}

int TBIG::get_warnings() const noexcept {
  return static_cast<int>(std::ranges::count(_diagnostics, Severity::Warning,
                                             &Diagnostic::severity));
}

int TBIG::get_notes() const noexcept {
  return static_cast<int>(
      std::ranges::count(_diagnostics, Severity::Note, &Diagnostic::severity));
}

void TBIG::report() const {
  std::println("name:      {}", _name);
  std::println("file:      {}", _filePath.string());
  std::println("storage:   {}", _data ? "memory" : "disk");
  std::println("data:      {} bytes @ {}", _dataSize, _dataOffset);
  std::println("images:    {}", _images);
  std::println("size:      {} x {}, tiles {}, spectra {}", _width, _height,
               _tiles, _spectra);
  std::println("type:      {}", get_type());
  std::println("space:     {}", get_space());
  std::println("dpi/ppmm:  {} / {}", _dpi, _ppmm);
  std::println("angles:    ideal {}, real {}, device {}", !_anglesIdeal.empty(),
               !_anglesReal.empty(), !_anglesDevice.empty());
  std::println("warnings:  {}, notes: {}", get_warnings(), get_notes());
  for (const auto &d : _diagnostics)
    std::println("  {}: {}",
                 d.severity == Severity::Warning ? "warning" : "note", d.text);
}

//=====================================================================================
// private
//=====================================================================================

void TBIG::loadImpl(const std::filesystem::path &file, bool useMem,
                    std::int64_t memLimit) {
  namespace fs = std::filesystem;

  std::error_code ec;
  if (!fs::is_regular_file(file, ec))
    fail(file, "file not found or not a regular file");
  const auto fileSize = static_cast<std::int64_t>(fs::file_size(file, ec));
  if (ec)
    fail(file, std::format("cannot get file size ({})", ec.message()));

  std::ifstream in(file, std::ios::binary);
  if (!in)
    fail(file, "cannot open file");

  _filePath = file;
  _name = file.string(); // default, chunk 18 overrides it

  std::int64_t dataOffset = -1;
  std::int64_t dataSize = 0;

  std::int64_t pos = 0;
  while (pos < fileSize) {
    if (fileSize - pos < 16)
      fail(file, "truncated chunk header");

    const auto id = readValue<std::int64_t>(in, file, "chunk id");
    const auto size = readValue<std::int64_t>(in, file, "chunk size");
    const std::int64_t payload = pos + 16;
    if (size < 0 || size > fileSize - payload)
      fail(file, std::format("found damaged chunk (id {}, size {})", id, size));

    switch (id) {
    case kWidth:
      _width = readPositive(in, file, size, "width");
      break;
    case kHeight:
      _height = readPositive(in, file, size, "height");
      break;
    case kSpectra:
      _spectra = readPositive(in, file, size, "number of spectra");
      break;
    case kTiles:
      _tiles = readPositive(in, file, size, "number of tiles");
      break;
    case kImages:
      requireSize(file, size, 8, "images");
      _images = readValue<std::int64_t>(in, file, "number of images");
      if (_images < 0)
        fail(file, "strange number of images");
      break;
    case kType:
      requireSize(file, size, 8, "type");
      _type = static_cast<DataType>(readValue<std::int64_t>(in, file, "type"));
      break;
    case kSpace:
      requireSize(file, size, 8, "colour space");
      _space = static_cast<ColorSpace>(
          readValue<std::int64_t>(in, file, "colour space"));
      break;
    case kPpmm:
      requireSize(file, size, 4, "ppmm");
      _ppmm = readValue<float>(in, file, "ppmm");
      break;
    case kDpi:
      requireSize(file, size, 4, "dpi");
      _dpi = readValue<float>(in, file, "dpi");
      break;
    case kData:
      dataOffset = payload; // read later (needs the layout)
      dataSize = size;
      break;
    case kMap:
      _map.resize(static_cast<std::size_t>(size));
      if (!in.read(reinterpret_cast<char *>(_map.data()), size))
        fail(file, "could not read index map");
      break;
    case kAnglesIdeal:
      _anglesIdeal = readFloats(in, file, size, "ideal angles");
      break;
    case kAnglesReal:
      _anglesReal = readFloats(in, file, size, "real angles");
      break;
    case kAnglesDevice:
      _anglesDevice = readFloats(in, file, size, "device angles");
      break;
    case kText:
      _text = readString(in, file, size, "text");
      break;
    case kName:
      _name = readString(in, file, size, "name");
      break;
    case kXml:
      _xml = readString(in, file, size, "xml");
      break;
    default:
      note(std::format("skipped unknown chunk (id {}, {} bytes)", id, size));
      break;
    }

    pos = payload + size; // always jump by the chunk size (padding!)
    in.clear();
    in.seekg(pos);
  }

  finalize(file, dataOffset, dataSize, useMem, memLimit);
}

void TBIG::finalize(const std::filesystem::path &file, std::int64_t dataOffset,
                    std::int64_t dataSize, bool useMem, std::int64_t memLimit) {
  const bool hasData = dataOffset >= 0;
  if (hasData && _images < 1)
    fail(file, "unexpected data (no images expected)");

  if (_space == ColorSpace::Unknown)
    note("unknown color space");
  else if (static_cast<std::int64_t>(_space) < 1 ||
           static_cast<std::int64_t>(_space) > 3)
    warning("unsupported color space");
  if (_ppmm <= 0.0f)
    note("ppmm not present");
  if (_dpi <= 0.0f)
    note("dpi not present");
  if (_text.empty())
    note("no text file included");
  if (_xml.empty())
    note("no xml file included");

  if (_images < 1) {
    note("no images");
    _map.clear();
    return;
  }

  if (_width < 1)
    fail(file, "width value error or missing");
  if (_height < 1)
    fail(file, "height value error or missing");
  if (_spectra < 1)
    fail(file, "spectra value error or missing");
  if (!hasData)
    fail(file, "data chunk missing");
  if (_type != DataType::Mixed && _type != DataType::Half &&
      _type != DataType::Float)
    fail(file, std::format("unsupported data type ({})",
                           static_cast<std::int64_t>(_type)));

  // Angles: need 4 floats per image, a longer chunk is trimmed.
  const auto checkAngles = [&](std::vector<float> &v, const char *what) {
    if (v.empty()) {
      note(std::format("{} angles not present", what));
      return;
    }
    const auto need = static_cast<std::size_t>(4 * _images);
    if (v.size() < need)
      fail(file, std::format("{} angles chunk is too short", what));
    v.resize(need);
  };
  checkAngles(_anglesIdeal, "ideal");
  checkAngles(_anglesReal, "real");
  checkAngles(_anglesDevice, "device");

  // Layout
  const std::int64_t imageSamples = mulChecked(
      file, mulChecked(file, mulChecked(file, _height, _width), _spectra),
      _tiles);
  std::int64_t required = 0;

  if (_type == DataType::Mixed) {
    if (_map.size() < static_cast<std::size_t>(_images))
      fail(file, "index map missing or too short (mixed data type)");
    _map.resize(static_cast<std::size_t>(_images));
    _begins.resize(static_cast<std::size_t>(_images));
    for (std::size_t i = 0; i < _map.size(); ++i) {
      if (_map[i] != 2 && _map[i] != 4)
        fail(file,
             std::format("invalid element size {} in index map (image {})",
                         _map[i], i));
      _begins[i] = required;
      required =
          addChecked(file, required, mulChecked(file, imageSamples, _map[i]));
    }
  } else {
    if (!_map.empty()) {
      warning("unexpected map");
      _map.clear();
    }
    _elemSize = _type == DataType::Half ? 2 : 4;
    _imageBytes =
        mulChecked(file, imageSamples, static_cast<std::int64_t>(_elemSize));
    required = mulChecked(file, _imageBytes, _images);
  }

  if (dataSize < required)
    fail(file,
         std::format("data chunk is shorter than expected ({} < {} bytes)",
                     dataSize, required));
  if (dataSize - required >= 8)
    warning(std::format("data chunk is longer than expected ({} > {} bytes)",
                        dataSize, required));
  if (_spectra < 3)
    warning(
        "less than 3 spectra, get_pixel() returns the first channel as grey");

  // Data
  _dataOffset = dataOffset;
  _dataSize = dataSize;

  if (useMem && (memLimit < 0 || dataSize <= memLimit)) {
    try {
      auto buffer = std::make_unique_for_overwrite<std::byte[]>(
          static_cast<std::size_t>(dataSize));
      std::ifstream in(file, std::ios::binary);
      in.seekg(dataOffset);
      if (!in.read(reinterpret_cast<char *>(buffer.get()),
                   static_cast<std::streamsize>(dataSize)))
        fail(file, "could not read data");
      _data = std::move(buffer);
    } catch (const std::bad_alloc &) {
      warning("allocation failed, data will be read from disk");
    }
  }

  if (_data) {
    note("data loaded in memory");
  } else {
    auto stream = std::make_unique<Stream>();
    stream->file.open(file, std::ios::binary);
    if (!stream->file)
      fail(file, "cannot open file for reading data");
    _stream = std::move(stream);
    note("data read from file");
  }
}

std::int64_t TBIG::imageOffset(int which) const noexcept {
  return _type == DataType::Mixed
             ? _begins[static_cast<std::size_t>(which)]
             : static_cast<std::int64_t>(which) * _imageBytes;
}

bool TBIG::readBytes(std::int64_t offset,
                     std::span<std::byte> out) const noexcept {
  const auto n = static_cast<std::int64_t>(out.size());
  if (offset < 0 || offset > _dataSize - n)
    return false;

  if (_data) {
    std::memcpy(out.data(), _data.get() + offset, out.size());
    return true;
  }
  if (_stream) {
    std::scoped_lock lock(_stream->mutex);
    auto &f = _stream->file;
    f.clear();
    f.seekg(_dataOffset + offset);
    f.read(reinterpret_cast<char *>(out.data()),
           static_cast<std::streamsize>(out.size()));
    return static_cast<bool>(f);
  }
  return false;
}
