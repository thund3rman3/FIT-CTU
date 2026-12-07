#include "objLoader.h"

#include "../../external/TBIG.h"
#include "../../external/TBRDF.h"
#include "../scene/btf.h"
#include <filesystem>

#include "../scene/texture.h"

sObjLoader::sObjLoader() {
  tinyobj::ObjReaderConfig reader_config;
  reader_config.mtl_search_path = cfg.MAT_PATH; // Path to material files

  tinyobj::ObjReader reader;

  if (!reader.ParseFromFile(cfg.SCENE_PATH, reader_config)) {
    if (!reader.Error().empty()) {
      std::cerr << "TinyObjReader: " << reader.Error();
    }
  }

  if (!reader.Warning().empty()) {
    std::cout << "TinyObjReader: " << reader.Warning();
  }

  auto &attrib = reader.GetAttrib();
  auto &shapes = reader.GetShapes();
  auto &materials = reader.GetMaterials();

  readMaterials(materials);
  std::vector<uint32_t> lit_triangles;

  readTriangles(attrib, shapes, lit_triangles);
  readLightTriangles(lit_triangles);

  logger._cntTriangles = _sceneTriangles.size();
  logger._cntMaterials = _sceneMaterials.size();
  logger._cntLights = _lightTriangles.size();
}

void sObjLoader::readTriangles(const tinyobj::attrib_t &attrib,
                               const std::vector<tinyobj::shape_t> &shapes,
                               std::vector<uint32_t> &lit_triangles) {
  uint32_t tri_idx = 0;
  // Save tris to scene DS

  const size_t baseTri = _sceneTriangles.size();
  std::vector<vec3> tanAccum(attrib.vertices.size() / 3);
  std::vector<float> tanW(tanAccum.size(), 0.0f);
  std::vector<std::array<int, 3>> triVertIdx;

  for (size_t s = 0; s < shapes.size(); s++) {
    // Loop over faces(polygon)
    size_t index_offset = 0;
    for (size_t f = 0; f < shapes[s].mesh.num_face_vertices.size(); f++) {
      size_t fv = size_t(shapes[s].mesh.num_face_vertices[f]);
      sTriangle tri;
      std::array<int, 3> vIdx{};
      bool hasNormals = true;
      // Loop over vertices in the face.
      for (size_t v = 0; v < fv; v++) {
        // access to vertex
        tinyobj::index_t idx = shapes[s].mesh.indices[index_offset + v];
        vIdx[v] = idx.vertex_index;
        tinyobj::real_t vx = attrib.vertices[3 * size_t(idx.vertex_index) + 0];
        tinyobj::real_t vy = attrib.vertices[3 * size_t(idx.vertex_index) + 1];
        tinyobj::real_t vz = attrib.vertices[3 * size_t(idx.vertex_index) + 2];
        tri._vertices[v] = vec3(vx, vy, vz);

        // Update scene AABB
        sceneAABB.update(tri._vertices[v]);

        // centroid
        tri._centeroid += tri._vertices[v];

        // Check if `normal_index` is zero or positive. negative = no normal
        // data
        if (idx.normal_index >= 0) {
          tinyobj::real_t nx = attrib.normals[3 * size_t(idx.normal_index) + 0];
          tinyobj::real_t ny = attrib.normals[3 * size_t(idx.normal_index) + 1];
          tinyobj::real_t nz = attrib.normals[3 * size_t(idx.normal_index) + 2];
          tri._normals[v] = vec3(nx, ny, nz);
        } else {
          hasNormals = false;
          tri._normals[v] = vec3();
        }

        // Check if `texcoord_index` is zero or positive. negative = no texcoord
        // data
        if (idx.texcoord_index >= 0) {
          tinyobj::real_t tx =
              attrib.texcoords[2 * size_t(idx.texcoord_index) + 0];
          tinyobj::real_t ty =
              attrib.texcoords[2 * size_t(idx.texcoord_index) + 1];
          tri._uvs[v] = vec3(tx, ty, 0.0f);
        } else {
          tri._uvs[v] = vec3();
        }
      }

      tri._aabb = sAABB(tri._vertices);
      tri._centeroid = tri._centeroid / 3.0f;
      tri._matIdx = shapes[s].mesh.material_ids[f];

      computeNormalsUVsTangents(tri, hasNormals);

      if (tri._tangents[0].length() > 0.5f) {
        float area = cross(tri._vertices[1] - tri._vertices[0],
                           tri._vertices[2] - tri._vertices[0])
                         .length();
        for (int k = 0; k < 3; ++k) {
          tanAccum[vIdx[k]] += tri._tangents[0] * area;
          tanW[vIdx[k]] += area;
        }
      }
      triVertIdx.push_back(vIdx);

      _sceneTriangles.emplace_back(tri);

      if (_sceneMaterials[tri._matIdx]._emission.x > 0.0f ||
          _sceneMaterials[tri._matIdx]._emission.y > 0.0f ||
          _sceneMaterials[tri._matIdx]._emission.z > 0.0f)
        lit_triangles.push_back(tri_idx);

      ++tri_idx;
      index_offset += fv;
    }
  }
  for (size_t i = 0; i < triVertIdx.size(); ++i) {
    sTriangle &tri = _sceneTriangles[baseTri + i];
    for (int k = 0; k < 3; ++k) {
      int vi = triVertIdx[i][k];
      const vec3 &n = tri._normals[k];
      const vec3 acc = tanAccum[vi];

      // Pól: tangenty kolem se vyruší (|acc| << tanW) -> ponech face tangentu
      vec3 src = (tanW[vi] > 0.0f && acc.length() > 0.3f * tanW[vi])
                     ? acc
                     : tri._tangents[k];
      vec3 t = src - n * dot(n, src);

      if (t.length() < 1e-6f) // degenerace: libovolná kolmice k n
        t = (std::abs(n.x) < 0.9f) ? cross(n, vec3(1, 0, 0))
                                   : cross(n, vec3(0, 1, 0));

      tri._tangents[k] = t.normalize();
    }
  }
}

void sObjLoader::computeNormalsUVsTangents(sTriangle &tri, bool hasNormals) {
  // Compute face normal if not provided in the obj file
  vec3 a = tri._vertices[0], b = tri._vertices[1], c = tri._vertices[2];
  vec3 edge1 = b - a;
  vec3 edge2 = c - a;
  vec3 faceNormal = cross(edge1, edge2);

  if (!hasNormals) {
    faceNormal = faceNormal.normalize();
    tri._normals[0] = faceNormal;
    tri._normals[1] = faceNormal;
    tri._normals[2] = faceNormal;
  }

  // TexScale compute
  vec3 uv0 = tri._uvs[0], uv1 = tri._uvs[1], uv2 = tri._uvs[2];
  float edgeU1 = uv1.x - uv0.x;
  float edgeV1 = uv1.y - uv0.y;
  float edgeU2 = uv2.x - uv0.x;
  float edgeV2 = uv2.y - uv0.y;

  float geoArea = faceNormal.length() * 0.5f;
  float uvArea = std::abs((edgeU1 * edgeV2 - edgeV1 * edgeU2) * 0.5f);
  float texScale = geoArea > gEpsilon ? std::sqrt(uvArea / geoArea) : 1.0f;
  tri._texScale = texScale;

  vec3 deltaUV1 = uv1 - uv0;
  vec3 deltaUV2 = uv2 - uv0;
  float det = deltaUV1.x * deltaUV2.y - deltaUV2.x * deltaUV1.y;

  if (std::abs(det) < 1e-8f) {
    tri._tangents[0] = tri._tangents[1] = tri._tangents[2] = vec3();
    return;
  }

  float denom = 1.0f / det;

  float tX = denom * (deltaUV2.y * edge1.x - deltaUV1.y * edge2.x);
  float tY = denom * (deltaUV2.y * edge1.y - deltaUV1.y * edge2.y);
  float tZ = denom * (deltaUV2.y * edge1.z - deltaUV1.y * edge2.z);

  vec3 flatTangent(tX, tY, tZ);
  flatTangent = flatTangent.normalize();

  for (uint32_t i = 0; i < DIM; ++i) {
    // vec3 n = tri._normals[i];
    // // Gram-Schmidt: T = T - N * dot(N, T)
    // vec3 t = flatTangent - n * dot(n, flatTangent);
    // tri._tangents[i] = t.normalize();
    tri._tangents[i] = flatTangent;
  }
}

template <class T>
using TCache = std::unordered_map<std::string, std::shared_ptr<const T>>;

constexpr auto normalizeKey = [](std::string_view file) {
  return std::filesystem::path(file).lexically_normal().generic_string();
};

template <class T>
std::shared_ptr<const T> getDataFromCache(TCache<T> &cache,
                                          std::string_view path, auto &&make) {
  std::string key = normalizeKey(path);
  if (const auto it = cache.find(key); it != cache.end())
    return it->second;
  std::shared_ptr<const T> data = make();
  cache.emplace(key, data);
  return data;
}

void sObjLoader::readMaterials(
    const std::vector<tinyobj::material_t> &materials) {
  _sceneMaterials.reserve(materials.size());

  TCache<cTexture> albedoCache;
  TCache<cTexture> normalCache;
  TCache<BRDF> brdfCache;
  TCache<cBtf> btfCache;

  for (const auto &m : materials) {
    sMaterial &mat = _sceneMaterials.emplace_back(
        vec3(m.diffuse), vec3(m.specular), vec3(m.transmittance),
        vec3(m.emission), m.shininess, m.ior);

    if (!m.diffuse_texname.empty()) {
      const std::string &path = m.diffuse_texname;
      std::cout << "Loading texture: " << path << std::endl;

      if (path.ends_with(".bin")) {
        mat._brdf = getDataFromCache(brdfCache, path, [&path] {
          return std::make_shared<const BRDF>(path);
        });
      } else if (path.ends_with(".big")) {
        mat._btf = getDataFromCache(btfCache, path, [&path] {
          TBIG big(path, true, -1);
          if (big.isLoaded()) {
            big.report();
          }
          return std::make_shared<const cBtf>(std::move(big),
                                              "scenes/BTF/cubemaps/081/0256");
        });
      } else {
        mat._albedoTex = getDataFromCache(albedoCache, path, [&path] {
          return std::make_shared<const cTexture>(path, true);
        });
      }
    }

    if (!m.normal_texname.empty()) {
      const std::string &path = m.normal_texname;
      std::cout << "Loading normal texture: " << path << std::endl;
      mat._normalTex = getDataFromCache(normalCache, path, [&path] {
        return std::make_shared<cTexture>(path, false);
      });
    }
  }
}

void sObjLoader::readLightTriangles(
    const std::vector<uint32_t> &lit_triangles) {
  float light_area = 0.0f;
  vec3 emission;

  for (size_t i = 0; i < lit_triangles.size(); ++i) {
    sTriangle tri = _sceneTriangles[lit_triangles[i]];
    vec3 a = tri._vertices[0], b = tri._vertices[1], c = tri._vertices[2];

    emission = _sceneMaterials[tri._matIdx]._emission;
    vec3 normal = cross(b - a, c - a);
    light_area = normal.length() * 0.5f;
    _lightTriangles.emplace_back(std::move(tri._vertices), normal.normalize(),
                                 emission, light_area);
  }
}