#include "btf.h"

#include <cmath>
#include <format>
#include <numbers>
#include <stdexcept>
#include <string>

cBtf::cBtf(std::shared_ptr<const TBIG> big) : _big(std::move(big)) {
  if (!_big || !_big->isLoaded() || _big->get_images() < 1)
    throw std::runtime_error("cBtf: BIG file is not loaded or has no images");
  if (_big->get_width() < 1 || _big->get_height() < 1)
    throw std::runtime_error("cBtf: invalid image size");

  const int count = static_cast<int>(_big->get_images());

  // 1) Angle set: ideal -> real -> device, the first one with non-zero content.
  int set = -1;
  for (int s = 0; s < 3 && set < 0; ++s) {
    for (int k = 0; k < count && set < 0; ++k) {
      const auto a = _big->get_angles(k);
      for (int c = 0; c < 4; ++c) {
        if (a[static_cast<std::size_t>(4 * s + c)] != 0.0f) {
          set = s;
          break;
        }
      }
    }
  }
  if (set < 0)
    throw std::runtime_error("cBtf: BIG file contains no angles");

  // 2) Units: degrees (theta up to 75, phi up to 360) or radians.
  float maxAngle = 0.0f;
  for (int k = 0; k < count; ++k) {
    const auto a = _big->get_angles(k);
    for (int c = 0; c < 4; ++c)
      maxAngle = std::max(maxAngle,
                          std::abs(a[static_cast<std::size_t>(4 * set + c)]));
  }
  const float toRad = maxAngle > 2.0f * PI + 1e-3f ? PI / 180.0f : 1.0f;

  const auto toDir = [toRad](float theta, float phi) {
    theta *= toRad;
    phi *= toRad;
    return vec3{std::sin(theta) * std::cos(phi),
                std::sin(theta) * std::sin(phi), std::cos(theta)};
  };

  // 3) Group the directions of all images into unique view / light samples and
  // build the
  //    (view, light) -> image table. `mergeCos` is the similarity of two
  //    directions that are still the same sample. Ideal angles succeed at the
  //    first (tightest) tolerance, noisy "real" angles need a looser one (the
  //    grid spacing is >= ~15 deg, so <= 7 deg is safe).
  const auto build = [&](float mergeCos) -> std::string {
    struct Cluster {
      vec3 first;
      vec3 sum;
    };
    std::vector<Cluster> lights, views;
    const auto assign = [mergeCos](std::vector<Cluster> &list, const vec3 &d) {
      for (std::size_t i = 0; i < list.size(); ++i) {
        const vec3 &f = list[i].first;
        if (f.x * d.x + f.y * d.y + f.z * d.z > mergeCos) {
          list[i].sum = vec3(list[i].sum.x + d.x, list[i].sum.y + d.y,
                             list[i].sum.z + d.z);
          return static_cast<int>(i);
        }
      }
      list.push_back({d, d});
      return static_cast<int>(list.size() - 1);
    };

    std::vector<int> lightOf(static_cast<std::size_t>(count));
    std::vector<int> viewOf(static_cast<std::size_t>(count));
    const auto base = static_cast<std::size_t>(4 * set);
    for (int k = 0; k < count; ++k) {
      const auto a = _big->get_angles(k);
      lightOf[static_cast<std::size_t>(k)] =
          assign(lights, toDir(a[base + 0], a[base + 1]));
      viewOf[static_cast<std::size_t>(k)] =
          assign(views, toDir(a[base + 2], a[base + 3]));
    }

    if (lights.size() * views.size() != static_cast<std::size_t>(count))
      return std::format(
          "cBtf: {} images do not form a grid of {} views x {} lights", count,
          views.size(), lights.size());

    std::vector<int> imageOf(static_cast<std::size_t>(count), -1);
    for (int k = 0; k < count; ++k) {
      const std::size_t slot =
          static_cast<std::size_t>(viewOf[static_cast<std::size_t>(k)]) *
              lights.size() +
          static_cast<std::size_t>(lightOf[static_cast<std::size_t>(k)]);
      if (imageOf[slot] != -1)
        return std::format(
            "cBtf: images {} and {} have the same (view, light) pair",
            imageOf[slot], k);
      imageOf[slot] = k;
    }

    // Success: representative = normalized mean direction of the cluster.
    const auto commit = [](const std::vector<Cluster> &in,
                           std::vector<vec3> &out) {
      out.clear();
      for (const auto &c : in) {
        const float len = std::sqrt(c.sum.x * c.sum.x + c.sum.y * c.sum.y +
                                    c.sum.z * c.sum.z);
        out.push_back(vec3(c.sum.x / len, c.sum.y / len, c.sum.z / len));
      }
    };
    commit(lights, _lights);
    commit(views, _views);
    _imageOf = std::move(imageOf);
    return {};
  };

  std::string error;
  for (const float toleranceDeg : {1.0f, 3.0f, 5.0f, 7.0f}) {
    error = build(std::cos(toleranceDeg * PI / 180.0f));
    if (error.empty())
      break;
  }
  if (!error.empty())
    throw std::runtime_error(error);
}

int cBtf::nearest(const std::vector<vec3> &dirs, float x, float y,
                  float z) noexcept {
  int best = 0;
  float bestDot = -2.0f;
  for (std::size_t i = 0; i < dirs.size(); ++i) {
    const float d = dirs[i].x * x + dirs[i].y * y + dirs[i].z * z;
    if (d > bestDot) {
      bestDot = d;
      best = static_cast<int>(i);
    }
  }
  return best;
}

int cBtf::viewIndex(const vec3 &viewLocal) const noexcept {
  return nearest(_views, viewLocal.x, viewLocal.y, viewLocal.z);
}

int cBtf::lightIndex(const vec3 &lightLocal) const noexcept {
  return nearest(_lights, lightLocal.x, lightLocal.y, lightLocal.z);
}

vec3 cBtf::fetch(int viewIdx, int lightIdx, float u, float v) const noexcept {
  const int image = imageIndex(viewIdx, lightIdx);
  const int w = static_cast<int>(_big->get_width());
  const int h = static_cast<int>(_big->get_height());

  // Repeating texture space -> [0,1)
  u *= _repeat;
  v *= _repeat;
  u -= std::floor(u);
  v -= std::floor(v);
  if (_flipV)
    v = 1.0f - v;

  // Bilinear in the spatial domain (texel centres at +0.5)
  const float fx = u * static_cast<float>(w) - 0.5f;
  const float fy = v * static_cast<float>(h) - 0.5f;
  const float fx0 = std::floor(fx);
  const float fy0 = std::floor(fy);
  const float tx = fx - fx0;
  const float ty = fy - fy0;

  const auto wrap = [](int i, int n) { return ((i % n) + n) % n; };
  const int x0 = wrap(static_cast<int>(fx0), w);
  const int x1 = wrap(static_cast<int>(fx0) + 1, w);
  const int y0 = wrap(static_cast<int>(fy0), h);
  const int y1 = wrap(static_cast<int>(fy0) + 1, h);

  const auto p00 = _big->get_pixel(0, y0, x0, image);
  const auto p10 = _big->get_pixel(0, y0, x1, image);
  const auto p01 = _big->get_pixel(0, y1, x0, image);
  const auto p11 = _big->get_pixel(0, y1, x1, image);

  vec3 rgb;
  for (int c = 0; c < 3; ++c) {
    const float top = p00[c] + (p10[c] - p00[c]) * tx;
    const float bottom = p01[c] + (p11[c] - p01[c]) * tx;
    rgb[c] = top + (bottom - top) * ty;
  }
  return rgb;
}

vec3 cBtf::lookup(float u, float v, const vec3 &lightLocal,
                  const vec3 &viewLocal) const noexcept {
  if (lightLocal.z <= 0.0f ||
      viewLocal.z <= 0.0f) // BTF is measured on the upper hemisphere only
    return vec3();
  return fetch(viewIndex(viewLocal), lightIndex(lightLocal), u, v);
}
