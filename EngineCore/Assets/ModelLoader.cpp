#include "Assets/ModelLoader.h"
#include "Core/Log.h"
#include "Renderer/Texture.h"

#define CGLTF_IMPLEMENTATION
#include <cgltf.h>

#include <ufbx.h>

#define STB_IMAGE_IMPLEMENTATION
#include <stb_image.h>

#include <glm/gtc/type_ptr.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <unordered_map>

namespace fps::assets {

namespace {

std::string ToLowerExt(const std::string& path) {
    std::string ext = std::filesystem::path(path).extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) {
        return static_cast<char>(std::tolower(c));
    });
    return ext;
}

std::string DecodeUrlString(const char* raw) {
    if (!raw) return {};
    std::string out;
    const size_t len = std::strlen(raw);
    out.reserve(len);
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < len; ++i) {
        if (raw[i] == '%' && i + 2 < len) {
            const int hi = hexVal(raw[i + 1]);
            const int lo = hexVal(raw[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(raw[i] == '\\' ? '/' : raw[i]);
    }
    return out;
}

void DecomposeTRS(const glm::mat4& m, glm::vec3& outT, glm::quat& outR, glm::vec3& outS) {
    outT = glm::vec3(m[3]);
    glm::vec3 col0(m[0]);
    glm::vec3 col1(m[1]);
    glm::vec3 col2(m[2]);
    outS.x = glm::length(col0);
    outS.y = glm::length(col1);
    outS.z = glm::length(col2);
    if (outS.x < 1e-6f) outS.x = 1.0f;
    if (outS.y < 1e-6f) outS.y = 1.0f;
    if (outS.z < 1e-6f) outS.z = 1.0f;
    glm::mat3 rotMat(col0 / outS.x, col1 / outS.y, col2 / outS.z);
    if (glm::determinant(rotMat) < 0.0f) {
        outS.x = -outS.x;
        rotMat[0] = -rotMat[0];
    }
    outR = glm::normalize(glm::quat_cast(rotMat));
}

glm::mat4 ConvertUfbxMatrix(const ufbx_matrix& m) {
    glm::mat4 out(1.0f);
    out[0] = glm::vec4(static_cast<float>(m.m00), static_cast<float>(m.m10), static_cast<float>(m.m20), 0.0f);
    out[1] = glm::vec4(static_cast<float>(m.m01), static_cast<float>(m.m11), static_cast<float>(m.m21), 0.0f);
    out[2] = glm::vec4(static_cast<float>(m.m02), static_cast<float>(m.m12), static_cast<float>(m.m22), 0.0f);
    out[3] = glm::vec4(static_cast<float>(m.m03), static_cast<float>(m.m13), static_cast<float>(m.m23), 1.0f);
    return out;
}

// -----------------------------------------------------------------------------
// glTF 2.0 / GLB Loader (cgltf)
// -----------------------------------------------------------------------------
bool LoadGltfModel(const std::string& path, ModelAsset& outModel) {
    cgltf_options options = {};
    cgltf_data* data = nullptr;

    if (cgltf_parse_file(&options, path.c_str(), &data) != cgltf_result_success) {
        FPS_LOG_ERROR("cgltf failed to parse: %s", path.c_str());
        return false;
    }

    if (cgltf_load_buffers(&options, data, path.c_str()) != cgltf_result_success) {
        FPS_LOG_ERROR("cgltf failed to load buffers: %s", path.c_str());
        cgltf_free(data);
        return false;
    }

    ModelAsset asset;
    asset.sourcePath = path;
    const std::filesystem::path baseDir = std::filesystem::path(path).parent_path();

    // 1. Extract skeleton from first skin (if present)
    std::unordered_map<const cgltf_node*, int> nodeToBone;
    if (data->skins_count > 0) {
        const cgltf_skin& skin = data->skins[0];
        const size_t jointCount = std::min(skin.joints_count, static_cast<size_t>(kMaxBones));
        asset.skeleton.bones.resize(jointCount);
        asset.hasSkinning = (jointCount > 0);

        for (size_t i = 0; i < jointCount; ++i) {
            nodeToBone[skin.joints[i]] = static_cast<int>(i);
        }

        for (size_t i = 0; i < jointCount; ++i) {
            const cgltf_node* node = skin.joints[i];
            Bone& b = asset.skeleton.bones[i];
            b.name = node->name ? node->name : ("Bone_" + std::to_string(i));

            if (node->parent) {
                auto it = nodeToBone.find(node->parent);
                if (it != nodeToBone.end()) {
                    b.parentIndex = it->second;
                } else {
                    // Preserve non-bone ancestor world transform (e.g. Armature 0.01 scale / -90X rotation)
                    cgltf_float parentWorld[16] = {};
                    cgltf_node_transform_world(node->parent, parentWorld);
                    b.rootParentTransform = glm::make_mat4(parentWorld);
                }
            }

            if (node->has_matrix) {
                cgltf_float local16[16] = {};
                cgltf_node_transform_local(node, local16);
                DecomposeTRS(glm::make_mat4(local16), b.bindTranslation, b.bindRotation, b.bindScale);
            } else {
                if (node->has_translation) {
                    b.bindTranslation = {node->translation[0], node->translation[1], node->translation[2]};
                }
                if (node->has_rotation) {
                    b.bindRotation = glm::normalize(glm::quat(node->rotation[3], node->rotation[0], node->rotation[1], node->rotation[2]));
                }
                if (node->has_scale) {
                    b.bindScale = {node->scale[0], node->scale[1], node->scale[2]};
                }
            }
            if (skin.inverse_bind_matrices && i < skin.inverse_bind_matrices->count) {
                float mat[16] = {};
                cgltf_accessor_read_float(skin.inverse_bind_matrices, i, mat, 16);
                b.inverseBindMatrix = glm::make_mat4(mat);
            }
        }
    }

    // 2. Extract animations
    for (size_t a = 0; a < data->animations_count; ++a) {
        const cgltf_animation& anim = data->animations[a];
        AnimationClip clip;
        clip.name = anim.name ? anim.name : ("Clip_" + std::to_string(a));

        std::unordered_map<int, size_t> boneToTrackIdx;

        for (size_t c = 0; c < anim.channels_count; ++c) {
            const cgltf_animation_channel& ch = anim.channels[c];
            if (!ch.target_node || !ch.sampler || !ch.sampler->input || !ch.sampler->output) {
                continue;
            }
            auto it = nodeToBone.find(ch.target_node);
            if (it == nodeToBone.end()) {
                continue;
            }
            const int boneIdx = it->second;
            size_t trackIdx = 0;
            auto tit = boneToTrackIdx.find(boneIdx);
            if (tit == boneToTrackIdx.end()) {
                trackIdx = clip.tracks.size();
                boneToTrackIdx[boneIdx] = trackIdx;
                BoneAnimationTrack t;
                t.boneIndex = boneIdx;
                clip.tracks.push_back(std::move(t));
            } else {
                trackIdx = tit->second;
            }

            BoneAnimationTrack& track = clip.tracks[trackIdx];
            const cgltf_accessor* inAcc = ch.sampler->input;
            const cgltf_accessor* outAcc = ch.sampler->output;
            const size_t keyCount = std::min(inAcc->count, outAcc->count);

            for (size_t k = 0; k < keyCount; ++k) {
                float timeVal = 0.0f;
                cgltf_accessor_read_float(inAcc, k, &timeVal, 1);
                clip.duration = std::max(clip.duration, timeVal);

                if (ch.target_path == cgltf_animation_path_type_translation) {
                    float v[3] = {};
                    cgltf_accessor_read_float(outAcc, k, v, 3);
                    track.positions.push_back({timeVal, {v[0], v[1], v[2]}});
                } else if (ch.target_path == cgltf_animation_path_type_rotation) {
                    float q[4] = {0, 0, 0, 1};
                    cgltf_accessor_read_float(outAcc, k, q, 4);
                    track.rotations.push_back({timeVal, glm::normalize(glm::quat(q[3], q[0], q[1], q[2]))});
                } else if (ch.target_path == cgltf_animation_path_type_scale) {
                    float s[3] = {1, 1, 1};
                    cgltf_accessor_read_float(outAcc, k, s, 3);
                    track.scales.push_back({timeVal, {s[0], s[1], s[2]}});
                }
            }
        }

        if (!clip.tracks.empty()) {
            asset.skeleton.clips.push_back(std::move(clip));
        }
    }

    // 3. Extract meshes & primitives (indexed by cgltf_mesh* so scene nodes can share/instance meshes)
    std::unordered_map<const cgltf_mesh*, std::vector<int>> meshToSubMeshes;
    for (size_t m = 0; m < data->meshes_count; ++m) {
        const cgltf_mesh& mesh = data->meshes[m];
        auto& subList = meshToSubMeshes[&mesh];
        for (size_t p = 0; p < mesh.primitives_count; ++p) {
            const cgltf_primitive& prim = mesh.primitives[p];
            if (prim.type != cgltf_primitive_type_triangles) {
                continue;
            }

            const cgltf_accessor* posAcc = nullptr;
            const cgltf_accessor* normAcc = nullptr;
            const cgltf_accessor* uvAcc = nullptr;
            const cgltf_accessor* uv2Acc = nullptr;
            const cgltf_accessor* jointsAcc = nullptr;
            const cgltf_accessor* weightsAcc = nullptr;

            const int targetUvSet = (prim.material && prim.material->has_pbr_metallic_roughness &&
                                     prim.material->pbr_metallic_roughness.base_color_texture.texture)
                ? static_cast<int>(prim.material->pbr_metallic_roughness.base_color_texture.texcoord)
                : 0;

            for (size_t a = 0; a < prim.attributes_count; ++a) {
                const cgltf_attribute& attr = prim.attributes[a];
                if (attr.type == cgltf_attribute_type_position) posAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_normal) normAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_texcoord) {
                    if (static_cast<int>(attr.index) == targetUvSet || (!uvAcc && attr.index == 0)) uvAcc = attr.data;
                    if (attr.index == 1) uv2Acc = attr.data;
                }
                else if (attr.type == cgltf_attribute_type_joints && attr.index == 0) jointsAcc = attr.data;
                else if (attr.type == cgltf_attribute_type_weights && attr.index == 0) weightsAcc = attr.data;
            }

            if (!posAcc || posAcc->count == 0) {
                continue;
            }

            SubMeshData sub;
            sub.name = mesh.name ? mesh.name : ("Mesh_" + std::to_string(m));
            sub.isSkinned = (jointsAcc != nullptr && weightsAcc != nullptr && asset.hasSkinning);
            sub.hasUv2 = (uv2Acc != nullptr);
            sub.vertices.resize(posAcc->count);

            for (size_t v = 0; v < posAcc->count; ++v) {
                SkinnedVertex& sv = sub.vertices[v];
                float pos[3] = {};
                cgltf_accessor_read_float(posAcc, v, pos, 3);
                sv.position = {pos[0], pos[1], pos[2]};

                if (normAcc) {
                    float n[3] = {0, 1, 0};
                    cgltf_accessor_read_float(normAcc, v, n, 3);
                    sv.normal = {n[0], n[1], n[2]};
                }
                if (uvAcc) {
                    float uv[2] = {};
                    cgltf_accessor_read_float(uvAcc, v, uv, 2);
                    sv.uv = {uv[0], uv[1]};
                }
                if (uv2Acc) {
                    float uv2[2] = {};
                    cgltf_accessor_read_float(uv2Acc, v, uv2, 2);
                    sv.uv2 = {uv2[0], uv2[1]};
                } else {
                    sv.uv2 = sv.uv;
                }
                if (jointsAcc && weightsAcc) {
                    cgltf_uint j[4] = {0, 0, 0, 0};
                    float w[4] = {1, 0, 0, 0};
                    cgltf_accessor_read_uint(jointsAcc, v, j, 4);
                    cgltf_accessor_read_float(weightsAcc, v, w, 4);
                    const float sum = w[0] + w[1] + w[2] + w[3];
                    if (sum > 0.0001f) {
                        w[0] /= sum; w[1] /= sum; w[2] /= sum; w[3] /= sum;
                    }
                    sv.boneIndices = {
                        std::min<uint32_t>(j[0], kMaxBones - 1),
                        std::min<uint32_t>(j[1], kMaxBones - 1),
                        std::min<uint32_t>(j[2], kMaxBones - 1),
                        std::min<uint32_t>(j[3], kMaxBones - 1)
                    };
                    sv.boneWeights = {w[0], w[1], w[2], w[3]};
                }
            }

            if (prim.indices) {
                sub.indices.resize(prim.indices->count);
                for (size_t i = 0; i < prim.indices->count; ++i) {
                    sub.indices[i] = static_cast<uint32_t>(cgltf_accessor_read_index(prim.indices, i));
                }
            } else {
                sub.indices.resize(posAcc->count);
                for (size_t i = 0; i < posAcc->count; ++i) {
                    sub.indices[i] = static_cast<uint32_t>(i);
                }
            }

            // Material color, PBR factors & textures
            auto extractTexUri = [&](const cgltf_texture_view& view, std::string& outUri, std::string& outPath) {
                if (view.texture && view.texture->image && view.texture->image->uri &&
                    std::strncmp(view.texture->image->uri, "data:", 5) != 0) {
                    outUri = DecodeUrlString(view.texture->image->uri);
                    outPath = (baseDir / outUri).generic_string();
                }
            };

            if (prim.material) {
                if (prim.material->name) {
                    sub.materialName = prim.material->name;
                }
                sub.doubleSided = (prim.material->double_sided != 0);
                sub.emissiveColor = {
                    prim.material->emissive_factor[0],
                    prim.material->emissive_factor[1],
                    prim.material->emissive_factor[2]
                };
                extractTexUri(prim.material->normal_texture, sub.normalTextureUri, sub.normalTexturePath);
                extractTexUri(prim.material->emissive_texture, sub.emissiveTextureUri, sub.emissiveTexturePath);
            }
            if (prim.material && prim.material->has_pbr_metallic_roughness) {
                const auto& pbr = prim.material->pbr_metallic_roughness;
                sub.baseColor = {
                    pbr.base_color_factor[0],
                    pbr.base_color_factor[1],
                    pbr.base_color_factor[2],
                    pbr.base_color_factor[3]
                };
                sub.metallic = pbr.metallic_factor;
                sub.roughness = pbr.roughness_factor;
                extractTexUri(pbr.metallic_roughness_texture, sub.ormTextureUri, sub.ormTexturePath);
                if (pbr.base_color_texture.texture && pbr.base_color_texture.texture->image) {
                    const cgltf_image* img = pbr.base_color_texture.texture->image;
                    if (img->buffer_view && img->buffer_view->buffer && img->buffer_view->buffer->data) {
                        const uint8_t* ptr = static_cast<const uint8_t*>(img->buffer_view->buffer->data) + img->buffer_view->offset;
                        sub.embeddedTextureBytes.assign(ptr, ptr + img->buffer_view->size);
                        if (img->mime_type && std::strstr(img->mime_type, "jpeg") != nullptr) {
                            sub.embeddedTextureExt = ".jpg";
                        }
                    } else if (img->uri && std::strncmp(img->uri, "data:", 5) != 0) {
                        sub.diffuseTextureUri = DecodeUrlString(img->uri);
                        sub.diffuseTexturePath = (baseDir / sub.diffuseTextureUri).generic_string();
                    }
                }
            }

            subList.push_back(static_cast<int>(asset.subMeshes.size()));
            asset.subMeshes.push_back(std::move(sub));
        }
    }

    // 4. Preserve full glTF scene node hierarchy (pre-order topological traversal: parents precede children)
    auto addNodeRecursive = [&](auto&& self, const cgltf_node* node, int parentIdx) -> void {
        if (!node) return;
        const int myIdx = static_cast<int>(asset.nodes.size());
        ModelNode mn;
        mn.name = (node->name && node->name[0] != '\0') ? node->name : ("Node_" + std::to_string(myIdx));
        mn.parentIndex = parentIdx;

        cgltf_float mat16[16] = {};
        cgltf_node_transform_local(node, mat16);
        mn.localMatrix = glm::make_mat4(mat16);

        if (node->has_translation) {
            mn.translation = {node->translation[0], node->translation[1], node->translation[2]};
        }
        if (node->has_rotation) {
            mn.rotation = glm::normalize(glm::quat(node->rotation[3], node->rotation[0], node->rotation[1], node->rotation[2]));
        }
        if (node->has_scale) {
            mn.scale = {node->scale[0], node->scale[1], node->scale[2]};
        }

        std::vector<int> instancedSubMeshes;
        if (node->mesh) {
            auto mit = meshToSubMeshes.find(node->mesh);
            if (mit != meshToSubMeshes.end()) {
                if (node->has_mesh_gpu_instancing && node->mesh_gpu_instancing.attributes_count > 0) {
                    instancedSubMeshes = mit->second;
                } else {
                    mn.subMeshIndices = mit->second;
                }
            }
        }

        asset.nodes.push_back(std::move(mn));
        if (parentIdx >= 0) {
            asset.nodes[parentIdx].children.push_back(myIdx);
        }

        // Expand glTF EXT_mesh_gpu_instancing into child nodes sharing the same subMeshIndices
        // (ForwardRenderer automatically batches them into glDrawElementsInstanced!)
        if (!instancedSubMeshes.empty() && node->has_mesh_gpu_instancing) {
            const cgltf_accessor* accT = nullptr;
            const cgltf_accessor* accR = nullptr;
            const cgltf_accessor* accS = nullptr;
            size_t instCount = 0;
            for (size_t a = 0; a < node->mesh_gpu_instancing.attributes_count; ++a) {
                const auto& attr = node->mesh_gpu_instancing.attributes[a];
                if (!attr.data || !attr.name) continue;
                if (std::strcmp(attr.name, "TRANSLATION") == 0) {
                    accT = attr.data;
                    instCount = std::max(instCount, static_cast<size_t>(attr.data->count));
                } else if (std::strcmp(attr.name, "ROTATION") == 0) {
                    accR = attr.data;
                    instCount = std::max(instCount, static_cast<size_t>(attr.data->count));
                } else if (std::strcmp(attr.name, "SCALE") == 0) {
                    accS = attr.data;
                    instCount = std::max(instCount, static_cast<size_t>(attr.data->count));
                }
            }
            for (size_t ii = 0; ii < instCount; ++ii) {
                const int instNodeIdx = static_cast<int>(asset.nodes.size());
                ModelNode imn;
                imn.name = asset.nodes[myIdx].name + "_Inst_" + std::to_string(ii);
                imn.parentIndex = myIdx;
                if (accT && ii < accT->count) {
                    cgltf_float v[3] = {0.0f, 0.0f, 0.0f};
                    cgltf_accessor_read_float(accT, ii, v, 3);
                    imn.translation = {v[0], v[1], v[2]};
                }
                if (accR && ii < accR->count) {
                    cgltf_float q[4] = {0.0f, 0.0f, 0.0f, 1.0f};
                    cgltf_accessor_read_float(accR, ii, q, 4);
                    imn.rotation = glm::normalize(glm::quat(q[3], q[0], q[1], q[2]));
                }
                if (accS && ii < accS->count) {
                    cgltf_float s[3] = {1.0f, 1.0f, 1.0f};
                    cgltf_accessor_read_float(accS, ii, s, 3);
                    imn.scale = {s[0], s[1], s[2]};
                }
                imn.localMatrix = glm::translate(glm::mat4(1.0f), imn.translation) *
                                  glm::mat4_cast(imn.rotation) *
                                  glm::scale(glm::mat4(1.0f), imn.scale);
                imn.subMeshIndices = instancedSubMeshes;
                asset.nodes.push_back(std::move(imn));
                asset.nodes[myIdx].children.push_back(instNodeIdx);
            }
        }

        for (size_t c = 0; c < node->children_count; ++c) {
            self(self, node->children[c], myIdx);
        }
    };

    if (data->scene && data->scene->nodes_count > 0) {
        for (size_t i = 0; i < data->scene->nodes_count; ++i) {
            addNodeRecursive(addNodeRecursive, data->scene->nodes[i], -1);
        }
    } else {
        for (size_t i = 0; i < data->nodes_count; ++i) {
            if (data->nodes[i].parent == nullptr) {
                addNodeRecursive(addNodeRecursive, &data->nodes[i], -1);
            }
        }
    }

    cgltf_free(data);

    if (asset.subMeshes.empty()) {
        FPS_LOG_ERROR("glTF contained no triangle meshes: %s", path.c_str());
        return false;
    }

    FPS_LOG_INFO("Loaded glTF '%s': %zu meshes, %zu nodes, %zu bones, %zu animation clips",
                 path.c_str(), asset.subMeshes.size(), asset.nodes.size(), asset.skeleton.bones.size(), asset.skeleton.clips.size());
    outModel = std::move(asset);
    return true;
}

// -----------------------------------------------------------------------------
// FBX Loader (ufbx)
// -----------------------------------------------------------------------------
bool LoadFbxModel(const std::string& path, ModelAsset& outModel) {
    ufbx_load_opts opts = {};
    opts.target_axes = ufbx_axes_right_handed_y_up;
    opts.target_unit_meters = 1.0f;
    opts.space_conversion = UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;

    ufbx_error error = {};
    ufbx_scene* scene = ufbx_load_file(path.c_str(), &opts, &error);
    if (!scene) {
        FPS_LOG_ERROR("ufbx failed to load '%s': %s", path.c_str(), error.description.data);
        return false;
    }

    ModelAsset asset;
    asset.sourcePath = path;
    const std::filesystem::path baseDir = std::filesystem::path(path).parent_path();

    // 1. Collect skeleton bones from skin clusters
    std::unordered_map<const ufbx_node*, int> nodeToBone;
    std::vector<const ufbx_node*> boneNodes;

    for (size_t mi = 0; mi < scene->meshes.count; ++mi) {
        const ufbx_mesh* mesh = scene->meshes.data[mi];
        if (mesh->skin_deformers.count == 0) continue;
        const ufbx_skin_deformer* skin = mesh->skin_deformers.data[0];

        for (size_t ci = 0; ci < skin->clusters.count && boneNodes.size() < static_cast<size_t>(kMaxBones); ++ci) {
            const ufbx_skin_cluster* cluster = skin->clusters.data[ci];
            if (!cluster->bone_node) continue;
            if (nodeToBone.find(cluster->bone_node) != nodeToBone.end()) continue;

            const int boneIdx = static_cast<int>(boneNodes.size());
            nodeToBone[cluster->bone_node] = boneIdx;
            boneNodes.push_back(cluster->bone_node);

            Bone b;
            b.name = cluster->bone_node->name.length > 0 ? cluster->bone_node->name.data : ("Bone_" + std::to_string(boneIdx));
            // Store shared world-to-bind-bone matrix (inverse of bind_to_world) so all skinned meshes
            // in a multi-mesh FBX share the exact same inverse bind matrix after baking geometry_to_world.
            const ufbx_matrix worldToBindBone = ufbx_matrix_invert(&cluster->bind_to_world);
            b.inverseBindMatrix = ConvertUfbxMatrix(worldToBindBone);

            // Use node_to_parent so FBX pre-rotations/pivots are faithfully preserved
            DecomposeTRS(ConvertUfbxMatrix(cluster->bone_node->node_to_parent),
                         b.bindTranslation, b.bindRotation, b.bindScale);
            asset.skeleton.bones.push_back(std::move(b));
        }
    }

    // Resolve bone parent indices & preserve non-bone ancestor world transforms for root bones
    std::vector<glm::mat4> bindWorldMats(boneNodes.size(), glm::mat4(1.0f));
    for (size_t i = 0; i < boneNodes.size(); ++i) {
        bindWorldMats[i] = glm::inverse(asset.skeleton.bones[i].inverseBindMatrix);
        const ufbx_node* parent = boneNodes[i]->parent;
        if (parent) {
            auto it = nodeToBone.find(parent);
            if (it != nodeToBone.end()) {
                asset.skeleton.bones[i].parentIndex = it->second;
            } else {
                asset.skeleton.bones[i].rootParentTransform = ConvertUfbxMatrix(parent->node_to_world);
            }
        }
    }

    // Reconstruct true local bind-pose TRS from cluster bind_to_world matrices.
    // Many Maya/MotionBuilder FBX files (e.g. RifleAnimsetPro) export node_to_parent at frame 0
    // of an animation instead of the true T-pose bind pose, which breaks delta retargeting.
    for (size_t i = 0; i < boneNodes.size(); ++i) {
        Bone& b = asset.skeleton.bones[i];
        const glm::mat4 parentBindW = (b.parentIndex >= 0 && b.parentIndex < static_cast<int>(bindWorldMats.size()))
            ? bindWorldMats[b.parentIndex]
            : b.rootParentTransform;
        const glm::mat4 trueBindLocal = glm::inverse(parentBindW) * bindWorldMats[i];
        DecomposeTRS(trueBindLocal, b.bindTranslation, b.bindRotation, b.bindScale);
    }
    asset.hasSkinning = !asset.skeleton.bones.empty();

    // 2. Sample FBX animation stacks into AnimationClips (30 Hz)
    if (!boneNodes.empty()) {
        for (size_t si = 0; si < scene->anim_stacks.count; ++si) {
            const ufbx_anim_stack* stack = scene->anim_stacks.data[si];
            const double startTime = stack->time_begin;
            const double endTime = stack->time_end;
            const double duration = std::max(0.0, endTime - startTime);
            if (duration <= 0.001) continue;

            AnimationClip clip;
            clip.name = stack->name.length > 0 ? stack->name.data : ("AnimStack_" + std::to_string(si));
            clip.duration = static_cast<float>(duration);

            constexpr double kSampleRate = 30.0;
            const int numSamples = std::clamp(static_cast<int>(std::ceil(duration * kSampleRate)) + 1, 2, 600);

            clip.tracks.resize(boneNodes.size());
            for (size_t bi = 0; bi < boneNodes.size(); ++bi) {
                clip.tracks[bi].boneIndex = static_cast<int>(bi);
                clip.tracks[bi].positions.reserve(numSamples);
                clip.tracks[bi].rotations.reserve(numSamples);
                clip.tracks[bi].scales.reserve(numSamples);
            }

            for (int k = 0; k < numSamples; ++k) {
                const double frac = static_cast<double>(k) / static_cast<double>(numSamples - 1);
                const double sampleTime = startTime + frac * duration;
                const float relTime = static_cast<float>(frac * duration);

                for (size_t bi = 0; bi < boneNodes.size(); ++bi) {
                    const ufbx_transform tr = ufbx_evaluate_transform(stack->anim, boneNodes[bi], sampleTime);
                    clip.tracks[bi].positions.push_back({
                        relTime,
                        {static_cast<float>(tr.translation.x), static_cast<float>(tr.translation.y), static_cast<float>(tr.translation.z)}
                    });
                    clip.tracks[bi].rotations.push_back({
                        relTime,
                        glm::normalize(glm::quat(
                            static_cast<float>(tr.rotation.w),
                            static_cast<float>(tr.rotation.x),
                            static_cast<float>(tr.rotation.y),
                            static_cast<float>(tr.rotation.z)))
                    });
                    clip.tracks[bi].scales.push_back({
                        relTime,
                        {static_cast<float>(tr.scale.x), static_cast<float>(tr.scale.y), static_cast<float>(tr.scale.z)}
                    });
                }
            }

            asset.skeleton.clips.push_back(std::move(clip));
        }
    }

    auto extractFbxTex = [&](const ufbx_texture* tex, std::string& outUri, std::string& outPath, std::vector<uint8_t>* outEmbedded) {
        if (!tex) return;
        if (outEmbedded && tex->content.size > 0 && tex->content.data) {
            const uint8_t* ptr = static_cast<const uint8_t*>(tex->content.data);
            outEmbedded->assign(ptr, ptr + tex->content.size);
        }
        if (tex->relative_filename.length > 0) {
            outUri = DecodeUrlString(tex->relative_filename.data);
            outPath = (baseDir / outUri).generic_string();
        } else if (tex->filename.length > 0) {
            outUri = DecodeUrlString(tex->filename.data);
            outPath = outUri;
        }
    };

    auto applyFbxMaterial = [&](const ufbx_material* mat, SubMeshData& sub) {
        if (!mat) return;
        if (mat->name.length > 0) {
            sub.materialName = mat->name.data;
        }
        if (mat->pbr.base_color.has_value) {
            const ufbx_vec4 c = mat->pbr.base_color.value_vec4;
            sub.baseColor = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z), 1.0f};
        } else if (mat->fbx.diffuse_color.has_value) {
            const ufbx_vec4 c = mat->fbx.diffuse_color.value_vec4;
            sub.baseColor = {static_cast<float>(c.x), static_cast<float>(c.y), static_cast<float>(c.z), 1.0f};
        }
        if (mat->pbr.metalness.has_value) {
            sub.metallic = static_cast<float>(mat->pbr.metalness.value_real);
        }
        if (mat->pbr.roughness.has_value) {
            sub.roughness = static_cast<float>(mat->pbr.roughness.value_real);
        }

        const ufbx_texture* diffTex = mat->pbr.base_color.texture ? mat->pbr.base_color.texture : mat->fbx.diffuse_color.texture;
        if (!diffTex && mat->textures.count > 0) {
            diffTex = mat->textures.data[0].texture;
        }
        extractFbxTex(diffTex, sub.diffuseTextureUri, sub.diffuseTexturePath, &sub.embeddedTextureBytes);

        const ufbx_texture* normTex = mat->pbr.normal_map.texture
            ? mat->pbr.normal_map.texture
            : (mat->fbx.normal_map.texture ? mat->fbx.normal_map.texture : mat->fbx.bump.texture);
        extractFbxTex(normTex, sub.normalTextureUri, sub.normalTexturePath, nullptr);

        const ufbx_texture* roughTex = mat->pbr.roughness.texture ? mat->pbr.roughness.texture : mat->pbr.metalness.texture;
        extractFbxTex(roughTex, sub.ormTextureUri, sub.ormTexturePath, nullptr);

        const ufbx_texture* emisTex = mat->pbr.emission_color.texture ? mat->pbr.emission_color.texture : mat->fbx.emission_color.texture;
        extractFbxTex(emisTex, sub.emissiveTextureUri, sub.emissiveTexturePath, nullptr);
    };

    // 3. Extract triangulated meshes split by material parts + skin weights + node hierarchy
    std::vector<uint32_t> triIndices(64);
    std::vector<std::pair<uint32_t, float>> weightScratch;
    std::unordered_map<const ufbx_node*, std::vector<int>> fbxNodeSubMeshes;

    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        const ufbx_node* node = scene->nodes.data[ni];
        if (!node->mesh) continue;
        const ufbx_mesh* mesh = node->mesh;
        const ufbx_skin_deformer* skin = (mesh->skin_deformers.count > 0) ? mesh->skin_deformers.data[0] : nullptr;
        const bool isSkinned = (skin != nullptr && asset.hasSkinning);

        // Skinned FBX vertices are baked into shared bind-world space (node->geometry_to_world) so every
        // skinned mesh matches the shared inverse(bind_to_world) matrices regardless of per-mesh transforms.
        // Static FBX vertices bake geometry_to_node so node->node_to_parent handles hierarchical transforms!
        const glm::mat4 geomMat = isSkinned ? ConvertUfbxMatrix(node->geometry_to_world) : ConvertUfbxMatrix(node->geometry_to_node);
        const glm::mat3 geom3(geomMat);
        const glm::mat3 normMat = (std::fabs(glm::determinant(geom3)) > 1e-12f)
            ? glm::transpose(glm::inverse(geom3))
            : geom3;

        auto buildSubMeshFromFaces = [&](const uint32_t* faceIndices, size_t faceCount, const ufbx_material* mat, const std::string& subName) {
            SubMeshData sub;
            sub.name = subName;
            sub.isSkinned = isSkinned;
            sub.hasUv2 = (mesh->uv_sets.count > 1 && mesh->uv_sets.data[1].vertex_uv.exists);
            sub.vertices.reserve(faceCount * 3);
            sub.indices.reserve(faceCount * 3);
            applyFbxMaterial(mat, sub);

            for (size_t fi = 0; fi < faceCount; ++fi) {
                const uint32_t faceIdx = faceIndices ? faceIndices[fi] : static_cast<uint32_t>(fi);
                const ufbx_face face = mesh->faces.data[faceIdx];
                const size_t maxTris = face.num_indices >= 3 ? (face.num_indices - 2) * 3 : 0;
                if (maxTris == 0) continue;
                if (triIndices.size() < maxTris) triIndices.resize(maxTris);

                const size_t numTris = ufbx_triangulate_face(triIndices.data(), triIndices.size(), mesh, face);
                for (size_t ti = 0; ti < numTris * 3; ++ti) {
                    const uint32_t cornerIdx = triIndices[ti];
                    const ufbx_vec3 p = ufbx_get_vertex_vec3(&mesh->vertex_position, cornerIdx);

                    SkinnedVertex sv{};
                    const glm::vec4 wp = geomMat * glm::vec4(static_cast<float>(p.x), static_cast<float>(p.y), static_cast<float>(p.z), 1.0f);
                    sv.position = {wp.x, wp.y, wp.z};

                    if (mesh->vertex_normal.exists) {
                        const ufbx_vec3 n = ufbx_get_vertex_vec3(&mesh->vertex_normal, cornerIdx);
                        const glm::vec3 nn = normMat * glm::vec3(static_cast<float>(n.x), static_cast<float>(n.y), static_cast<float>(n.z));
                        const float nLen = glm::length(nn);
                        sv.normal = (nLen > 1e-6f) ? (nn / nLen) : glm::vec3{0.0f, 1.0f, 0.0f};
                    }
                    if (mesh->vertex_uv.exists) {
                        const ufbx_vec2 uv = ufbx_get_vertex_vec2(&mesh->vertex_uv, cornerIdx);
                        sv.uv = {static_cast<float>(uv.x), 1.0f - static_cast<float>(uv.y)};
                    }
                    if (sub.hasUv2) {
                        const ufbx_vec2 uv2 = ufbx_get_vertex_vec2(&mesh->uv_sets.data[1].vertex_uv, cornerIdx);
                        sv.uv2 = {static_cast<float>(uv2.x), 1.0f - static_cast<float>(uv2.y)};
                    } else {
                        sv.uv2 = sv.uv;
                    }

                    if (skin) {
                        const uint32_t vertIdx = mesh->vertex_indices.data[cornerIdx];
                        if (vertIdx < skin->vertices.count) {
                            const ufbx_skin_vertex svSkin = skin->vertices.data[vertIdx];
                            weightScratch.clear();
                            for (uint32_t wi = 0; wi < svSkin.num_weights; ++wi) {
                                const ufbx_skin_weight sw = skin->weights.data[svSkin.weight_begin + wi];
                                const ufbx_skin_cluster* cl = skin->clusters.data[sw.cluster_index];
                                auto it = nodeToBone.find(cl->bone_node);
                                if (it != nodeToBone.end() && sw.weight > 0.0) {
                                    weightScratch.emplace_back(static_cast<uint32_t>(it->second), static_cast<float>(sw.weight));
                                }
                            }
                            if (weightScratch.size() > 4) {
                                std::partial_sort(weightScratch.begin(), weightScratch.begin() + 4, weightScratch.end(),
                                                  [](const auto& a, const auto& b) { return a.second > b.second; });
                                weightScratch.resize(4);
                            }
                            uint32_t bIdx[4] = {0, 0, 0, 0};
                            float bWgt[4] = {0, 0, 0, 0};
                            float totalW = 0.0f;
                            for (size_t wi = 0; wi < weightScratch.size(); ++wi) {
                                bIdx[wi] = weightScratch[wi].first;
                                bWgt[wi] = weightScratch[wi].second;
                                totalW += bWgt[wi];
                            }
                            if (totalW > 0.0001f) {
                                sv.boneIndices = {bIdx[0], bIdx[1], bIdx[2], bIdx[3]};
                                sv.boneWeights = {bWgt[0] / totalW, bWgt[1] / totalW, bWgt[2] / totalW, bWgt[3] / totalW};
                            }
                        }
                    }

                    sub.indices.push_back(static_cast<uint32_t>(sub.vertices.size()));
                    sub.vertices.push_back(sv);
                }
            }

            if (!sub.vertices.empty()) {
                fbxNodeSubMeshes[node].push_back(static_cast<int>(asset.subMeshes.size()));
                asset.subMeshes.push_back(std::move(sub));
            }
        };

        const std::string baseNodeName = node->name.length > 0 ? node->name.data : ("FbxMesh_" + std::to_string(ni));
        if (mesh->material_parts.count > 1) {
            for (size_t pi = 0; pi < mesh->material_parts.count; ++pi) {
                const ufbx_mesh_part& part = mesh->material_parts.data[pi];
                if (part.num_faces == 0) continue;
                const ufbx_material* mat = (part.index < node->materials.count)
                    ? node->materials.data[part.index]
                    : (part.index < mesh->materials.count ? mesh->materials.data[part.index] : nullptr);
                std::string partName = baseNodeName;
                if (mat && mat->name.length > 0) {
                    partName += "_" + std::string(mat->name.data);
                }
                buildSubMeshFromFaces(part.face_indices.data, part.num_faces, mat, partName);
            }
        } else {
            const ufbx_material* mat = (node->materials.count > 0)
                ? node->materials.data[0]
                : (mesh->materials.count > 0 ? mesh->materials.data[0] : nullptr);
            buildSubMeshFromFaces(nullptr, mesh->faces.count, mat, baseNodeName);
        }
    }

    // 4. Preserve FBX scene node hierarchy (pre-order topological traversal: parents precede children)
    auto addFbxNodeRecursive = [&](auto&& self, const ufbx_node* node, int parentIdx) -> void {
        if (!node) return;
        const int myIdx = static_cast<int>(asset.nodes.size());
        ModelNode mn;
        mn.name = (node->name.length > 0) ? node->name.data : ("Node_" + std::to_string(myIdx));
        mn.parentIndex = parentIdx;
        mn.localMatrix = ConvertUfbxMatrix(node->node_to_parent);
        DecomposeTRS(mn.localMatrix, mn.translation, mn.rotation, mn.scale);

        auto mit = fbxNodeSubMeshes.find(node);
        if (mit != fbxNodeSubMeshes.end()) {
            mn.subMeshIndices = mit->second;
        }

        asset.nodes.push_back(std::move(mn));
        if (parentIdx >= 0) {
            asset.nodes[parentIdx].children.push_back(myIdx);
        }
        for (size_t c = 0; c < node->children.count; ++c) {
            self(self, node->children.data[c], myIdx);
        }
    };

    if (scene->root_node) {
        for (size_t c = 0; c < scene->root_node->children.count; ++c) {
            addFbxNodeRecursive(addFbxNodeRecursive, scene->root_node->children.data[c], -1);
        }
    }

    ufbx_free_scene(scene);

    if (asset.subMeshes.empty()) {
        FPS_LOG_ERROR("FBX contained no meshes: %s", path.c_str());
        return false;
    }

    FPS_LOG_INFO("Loaded FBX '%s': %zu meshes, %zu nodes, %zu bones, %zu animation clips",
                 path.c_str(), asset.subMeshes.size(), asset.nodes.size(), asset.skeleton.bones.size(), asset.skeleton.clips.size());
    outModel = std::move(asset);
    return true;
}

} // namespace

bool LoadModelFromFile(const std::string& path, ModelAsset& outModel) {
    const std::string ext = ToLowerExt(path);
    if (ext == ".gltf" || ext == ".glb") {
        return LoadGltfModel(path, outModel);
    }
    if (ext == ".fbx") {
        return LoadFbxModel(path, outModel);
    }
    FPS_LOG_ERROR("Unsupported model format '%s' (supported: .gltf, .glb, .fbx)", path.c_str());
    return false;
}

namespace {

bool UploadTextureRgbaWithMobileCap(int w, int h, const unsigned char* pixels, renderer::Texture& outTexture) {
#if defined(FPS_USE_GLES3)
    constexpr int kMobileMaxTexDim = 1024;
    if (w > kMobileMaxTexDim || h > kMobileMaxTexDim) {
        std::vector<uint8_t> cur(pixels, pixels + static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
        int cw = w;
        int ch = h;
        while (cw > kMobileMaxTexDim || ch > kMobileMaxTexDim) {
            const int nw = std::max(1, cw / 2);
            const int nh = std::max(1, ch / 2);
            std::vector<uint8_t> next(static_cast<size_t>(nw) * static_cast<size_t>(nh) * 4u);
            for (int y = 0; y < nh; ++y) {
                const int sy0 = std::min(y * 2, ch - 1);
                const int sy1 = std::min(sy0 + 1, ch - 1);
                for (int x = 0; x < nw; ++x) {
                    const int sx0 = std::min(x * 2, cw - 1);
                    const int sx1 = std::min(sx0 + 1, cw - 1);
                    const size_t i00 = (static_cast<size_t>(sy0) * cw + sx0) * 4u;
                    const size_t i10 = (static_cast<size_t>(sy0) * cw + sx1) * 4u;
                    const size_t i01 = (static_cast<size_t>(sy1) * cw + sx0) * 4u;
                    const size_t i11 = (static_cast<size_t>(sy1) * cw + sx1) * 4u;
                    const size_t dst = (static_cast<size_t>(y) * nw + x) * 4u;
                    for (size_t c = 0; c < 4u; ++c) {
                        next[dst + c] = static_cast<uint8_t>(
                            (static_cast<uint32_t>(cur[i00 + c]) + cur[i10 + c] + cur[i01 + c] + cur[i11 + c] + 2u) >> 2u);
                    }
                }
            }
            cur.swap(next);
            cw = nw;
            ch = nh;
        }
        return outTexture.CreateRGBA8(cw, ch, cur.data(), true);
    }
#endif
    return outTexture.CreateRGBA8(w, h, pixels, true);
}

} // namespace

bool LoadTextureFromFile(const std::string& path, renderer::Texture& outTexture) {
    int w = 0, h = 0, ch = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* pixels = stbi_load(path.c_str(), &w, &h, &ch, 4);
    if (!pixels) {
        return false;
    }
    const bool ok = UploadTextureRgbaWithMobileCap(w, h, pixels, outTexture);
    stbi_image_free(pixels);
    return ok;
}

bool LoadTextureFromMemory(const uint8_t* bytes, size_t byteSize, renderer::Texture& outTexture) {
    if (!bytes || byteSize == 0) return false;
    int w = 0, h = 0, ch = 0;
    stbi_set_flip_vertically_on_load(0);
    unsigned char* pixels = stbi_load_from_memory(bytes, static_cast<int>(byteSize), &w, &h, &ch, 4);
    if (!pixels) {
        return false;
    }
    const bool ok = UploadTextureRgbaWithMobileCap(w, h, pixels, outTexture);
    stbi_image_free(pixels);
    return ok;
}

} // namespace fps::assets
