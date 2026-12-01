/*
    cBtf.h
    BTF lookup on top of TBIG (UTIA / UBO angular sampling, e.g. 81 views x 81
   lights).

    BTF = 6D function: texel (x, y)  +  light direction  +  view direction.
    One image of the BIG file = one (view, light) pair, pixel (y, x) = texel.
    The directions of every image are stored in the file (angle chunks), so the
    image index is NOT computed from a hard-coded "81*view+light" formula, but
    from a table built at load time -> works for any ordering/sampling.

    Inputs of lookup():
      u, v        interpolated texture coordinates of the hit point
      lightLocal  unit direction hit point -> light  in the tangent frame (t, b,
   n) viewLocal   unit direction hit point -> camera in the tangent frame (t, b,
   n)
*/

#pragma once

#include <cstddef>
#include <memory>
#include <vector>

#include "../math/vec3.h"
#include "TBIG.h"

class cBtf {
public:
  /// Throws std::runtime_error when the file has no angles or the images do not
  /// form a view x light grid.
  cBtf() = default;

  explicit cBtf(TBIG big);

  /// Reflectance value for texture coordinates and local directions (black
  /// below the horizon).
  [[nodiscard]] vec3 lookup(float u, float v, const vec3 &lightLocal,
                            const vec3 &viewLocal) const noexcept;

  /// The same in two steps: the view index is constant for all light samples of
  /// one hit point.
  [[nodiscard]] int viewIndex(const vec3 &viewLocal) const noexcept;
  [[nodiscard]] int lightIndex(const vec3 &lightLocal) const noexcept;
  [[nodiscard]] vec3 fetch(int viewIdx, int lightIdx, float u,
                           float v) const noexcept;

  /// Image of the BIG file for a (view, light) pair of direction indices (for
  /// UBO 81x81: 81*view + light).
  [[nodiscard]] int imageIndex(int viewIdx, int lightIdx) const noexcept {
    return _imageOf[static_cast<std::size_t>(viewIdx) * _lights.size() +
                    static_cast<std::size_t>(lightIdx)];
  }

  /// repeat: how many times the BTF tile repeats per 1.0 of uv; flipV: image
  /// row 0 is at v = 1 (OBJ).
  void setUvTransform(float repeat, bool flipV) noexcept {
    _repeat = repeat;
    _flipV = flipV;
  }

  [[nodiscard]] int viewCount() const noexcept {
    return static_cast<int>(_views.size());
  }
  [[nodiscard]] int lightCount() const noexcept {
    return static_cast<int>(_lights.size());
  }
  [[nodiscard]] const TBIG &data() const noexcept { return _big; }

  [[nodiscard]] bool isLoaded() const noexcept { return !_imageOf.empty(); }

private:
  [[nodiscard]] static int nearest(const std::vector<vec3> &dirs, float x,
                                   float y, float z) noexcept;

  const TBIG& _big;
  std::vector<vec3> _views;
  std::vector<vec3> _lights;
  std::vector<int>
      _imageOf; // [view * lightCount + light] -> image index in the BIG file
  float _repeat = 1.0f;
  bool _flipV = true;
};
