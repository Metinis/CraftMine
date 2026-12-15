#include "GltfModel.h"

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iostream>
#include <iterator>

#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include "Graphics/Json.h"
#include "stb_image.h"

namespace {
    struct Reader {
        const Json& json;
        const std::vector<unsigned char>& bin;

        int components(const std::string& type) const {
            if (type == "SCALAR") return 1;
            if (type == "VEC2") return 2;
            if (type == "VEC3") return 3;
            if (type == "VEC4") return 4;
            if (type == "MAT4") return 16;
            return 0;
        }

        // All values of an accessor as floats (integers converted, normalized ones scaled to 0..1).
        std::vector<float> floats(const int index, int& count, int& perElement) const {
            std::vector<float> out;
            const Json& accessor = json["accessors"][static_cast<size_t>(index)];
            count = accessor["count"].integer();
            perElement = components(accessor["type"].string());
            const Json& view = json["bufferViews"][static_cast<size_t>(accessor["bufferView"].integer(-1))];
            if (view.isNull() || perElement == 0) return out;
            const int type = accessor["componentType"].integer();
            const bool normalized = accessor["normalized"].boolean();
            const size_t size = type == 5126 || type == 5125 ? 4 : type == 5123 || type == 5122 ? 2 : 1;
            const size_t stride = view.has("byteStride") ? static_cast<size_t>(view["byteStride"].integer()) : size * perElement;
            const size_t start = static_cast<size_t>(view["byteOffset"].integer()) + static_cast<size_t>(accessor["byteOffset"].integer());
            if (start + stride * (count > 0 ? count - 1 : 0) + size * perElement > bin.size()) {
                count = 0;
                return out;
            }
            out.reserve(static_cast<size_t>(count) * perElement);
            for (int i = 0; i < count; ++i) {
                const unsigned char* element = bin.data() + start + stride * static_cast<size_t>(i);
                for (int c = 0; c < perElement; ++c) {
                    const unsigned char* v = element + size * c;
                    float value = 0.0f;
                    switch (type) {
                        case 5126: std::memcpy(&value, v, 4); break;
                        case 5125: { uint32_t x; std::memcpy(&x, v, 4); value = static_cast<float>(x); break; }
                        case 5123: { uint16_t x; std::memcpy(&x, v, 2); value = normalized ? x / 65535.0f : x; break; }
                        case 5122: { int16_t x; std::memcpy(&x, v, 2); value = normalized ? std::max(x / 32767.0f, -1.0f) : x; break; }
                        case 5121: value = normalized ? v[0] / 255.0f : v[0]; break;
                        case 5120: { const auto x = static_cast<int8_t>(v[0]); value = normalized ? std::max(x / 127.0f, -1.0f) : x; break; }
                        default: break;
                    }
                    out.push_back(value);
                }
            }
            return out;
        }

        std::vector<uint32_t> indices(const int index) const {
            const Json& accessor = json["accessors"][static_cast<size_t>(index)];
            const Json& view = json["bufferViews"][static_cast<size_t>(accessor["bufferView"].integer(-1))];
            std::vector<uint32_t> out;
            if (view.isNull()) return out;
            const int count = accessor["count"].integer();
            const int type = accessor["componentType"].integer();
            const size_t size = type == 5125 ? 4 : type == 5123 ? 2 : 1;
            const size_t start = static_cast<size_t>(view["byteOffset"].integer()) + static_cast<size_t>(accessor["byteOffset"].integer());
            if (start + size * static_cast<size_t>(count) > bin.size()) return out;
            out.resize(static_cast<size_t>(count));
            for (int i = 0; i < count; ++i) {
                const unsigned char* v = bin.data() + start + size * static_cast<size_t>(i);
                if (size == 4) std::memcpy(&out[i], v, 4);
                else if (size == 2) { uint16_t x; std::memcpy(&x, v, 2); out[i] = x; }
                else out[i] = v[0];
            }
            return out;
        }
    };
}

bool GltfModel::load(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    const std::vector<unsigned char> data((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    auto u32 = [&data](const size_t at) {
        uint32_t v = 0;
        if (at + 4 <= data.size()) std::memcpy(&v, data.data() + at, 4);
        return v;
    };
    if (data.size() < 20 || u32(0) != 0x46546C67u /* glTF */ || u32(16) != 0x4E4F534Au /* JSON */) {
        std::cerr << "[Model] Not a binary glTF: " << path << std::endl;
        return false;
    }
    const size_t jsonLength = u32(12);
    const Json json = Json::parse(std::string(data.begin() + 20, data.begin() + static_cast<std::ptrdiff_t>(std::min(data.size(), 20 + jsonLength))));
    std::vector<unsigned char> bin;
    const size_t binChunk = 20 + jsonLength;
    if (binChunk + 8 <= data.size() && u32(binChunk + 4) == 0x004E4942u /* BIN */) {
        const size_t length = std::min<size_t>(u32(binChunk), data.size() - binChunk - 8);
        bin.assign(data.begin() + static_cast<std::ptrdiff_t>(binChunk + 8), data.begin() + static_cast<std::ptrdiff_t>(binChunk + 8 + length));
    }
    if (json.isNull()) {
        std::cerr << "[Model] Bad JSON in " << path << std::endl;
        return false;
    }
    const Reader reader{json, bin};

    // Nodes and their parents.
    const Json& jsonNodes = json["nodes"];
    nodes.assign(jsonNodes.size(), Node());
    for (size_t i = 0; i < jsonNodes.size(); ++i) {
        const Json& n = jsonNodes[i];
        Node& node = nodes[i];
        node.name = n["name"].string();
        if (n.has("matrix")) {
            node.hasMatrix = true;
            for (int k = 0; k < 16; ++k) glm::value_ptr(node.matrix)[k] = static_cast<float>(n["matrix"][static_cast<size_t>(k)].number());
        }
        if (n.has("translation")) node.translation = {n["translation"][0].number(), n["translation"][1].number(), n["translation"][2].number()};
        if (n.has("rotation")) node.rotation = glm::quat(static_cast<float>(n["rotation"][3].number()), static_cast<float>(n["rotation"][0].number()),
                                                         static_cast<float>(n["rotation"][1].number()), static_cast<float>(n["rotation"][2].number()));
        if (n.has("scale")) node.scale = {n["scale"][0].number(), n["scale"][1].number(), n["scale"][2].number()};
        for (const Json& child : n["children"].items()) {
            const int c = child.integer(-1);
            if (c >= 0 && static_cast<size_t>(c) < nodes.size()) nodes[static_cast<size_t>(c)].parent = static_cast<int>(i);
        }
    }

    // The first skin.
    const Json& skin = json["skins"][0];
    for (const Json& joint : skin["joints"].items()) skinJoints.push_back(joint.integer());
    if (skin.has("inverseBindMatrices")) {
        int count = 0, per = 0;
        const std::vector<float> m = reader.floats(skin["inverseBindMatrices"].integer(), count, per);
        for (int i = 0; i < count && per == 16; ++i) inverseBind.push_back(glm::make_mat4(m.data() + i * 16));
    }
    inverseBind.resize(skinJoints.size(), glm::mat4(1.0f));

    // Meshes: the first primitive of each.
    for (const Json& jsonMesh : json["meshes"].items()) {
        const Json& primitive = jsonMesh["primitives"][0];
        const Json& attributes = primitive["attributes"];
        Mesh mesh;
        mesh.material = primitive["material"].integer(0);
        int count = 0, per = 0;
        const std::vector<float> positions = reader.floats(attributes["POSITION"].integer(-1), count, per);
        for (int i = 0; i < count && per == 3; ++i) mesh.positions.emplace_back(positions[i * 3], positions[i * 3 + 1], positions[i * 3 + 2]);
        const size_t vertexCount = mesh.positions.size();
        if (attributes.has("NORMAL")) {
            const std::vector<float> normals = reader.floats(attributes["NORMAL"].integer(), count, per);
            for (int i = 0; i < count && per == 3; ++i) mesh.normals.emplace_back(normals[i * 3], normals[i * 3 + 1], normals[i * 3 + 2]);
        }
        if (attributes.has("TEXCOORD_0")) {
            const std::vector<float> uvs = reader.floats(attributes["TEXCOORD_0"].integer(), count, per);
            for (int i = 0; i < count && per == 2; ++i) mesh.uvs.emplace_back(uvs[i * 2], uvs[i * 2 + 1]);
        }
        if (attributes.has("JOINTS_0") && attributes.has("WEIGHTS_0")) {
            const std::vector<float> joints = reader.floats(attributes["JOINTS_0"].integer(), count, per);
            for (int i = 0; i < count && per == 4; ++i) {
                mesh.joints.emplace_back(static_cast<uint16_t>(joints[i * 4]), static_cast<uint16_t>(joints[i * 4 + 1]),
                                         static_cast<uint16_t>(joints[i * 4 + 2]), static_cast<uint16_t>(joints[i * 4 + 3]));
            }
            const std::vector<float> weights = reader.floats(attributes["WEIGHTS_0"].integer(), count, per);
            for (int i = 0; i < count && per == 4; ++i) mesh.weights.emplace_back(weights[i * 4], weights[i * 4 + 1], weights[i * 4 + 2], weights[i * 4 + 3]);
        }
        mesh.normals.resize(vertexCount, glm::vec3(0.0f, 1.0f, 0.0f));
        mesh.uvs.resize(vertexCount, glm::vec2(0.0f));
        mesh.joints.resize(vertexCount, glm::u16vec4(0));
        mesh.weights.resize(vertexCount, glm::vec4(0.0f));
        mesh.indices = reader.indices(primitive["indices"].integer(-1));
        // Indices must point at vertices.
        for (uint32_t& index : mesh.indices) {
            if (index >= vertexCount) index = 0;
        }
        meshes.push_back(std::move(mesh));
    }

    // Diffuse images of the materials (also of the specular-glossiness extension).
    std::vector<int> textureImage;
    for (const Json& texture : json["textures"].items()) textureImage.push_back(texture["source"].integer(-1));
    std::vector<int> imageIndex(json["images"].size(), -1);
    for (const Json& material : json["materials"].items()) {
        int texture = material["pbrMetallicRoughness"]["baseColorTexture"]["index"].integer(-1);
        if (texture < 0) texture = material["extensions"]["KHR_materials_pbrSpecularGlossiness"]["diffuseTexture"]["index"].integer(-1);
        const int image = texture >= 0 && static_cast<size_t>(texture) < textureImage.size() ? textureImage[static_cast<size_t>(texture)] : -1;
        if (image < 0 || static_cast<size_t>(image) >= imageIndex.size()) {
            materialImage.push_back(-1);
            continue;
        }
        if (imageIndex[static_cast<size_t>(image)] < 0) {
            const Json& jsonImage = json["images"][static_cast<size_t>(image)];
            const Json& view = json["bufferViews"][static_cast<size_t>(jsonImage["bufferView"].integer(-1))];
            const size_t start = static_cast<size_t>(view["byteOffset"].integer()), length = static_cast<size_t>(view["byteLength"].integer());
            Image decoded;
            int channels = 0;
            unsigned char* pixels = start + length <= bin.size()
                ? stbi_load_from_memory(bin.data() + start, static_cast<int>(length), &decoded.width, &decoded.height, &channels, 4) : nullptr;
            if (pixels != nullptr) {
                decoded.rgba.assign(pixels, pixels + static_cast<size_t>(decoded.width) * decoded.height * 4);
                stbi_image_free(pixels);
                imageIndex[static_cast<size_t>(image)] = static_cast<int>(images.size());
                images.push_back(std::move(decoded));
            }
        }
        materialImage.push_back(imageIndex[static_cast<size_t>(image)]);
    }

    // Animations: translation and rotation channels, linear.
    for (const Json& jsonAnimation : json["animations"].items()) {
        Animation animation;
        animation.name = jsonAnimation["name"].string();
        for (const Json& jsonChannel : jsonAnimation["channels"].items()) {
            const std::string& path = jsonChannel["target"]["path"].string();
            if (path != "translation" && path != "rotation") continue;
            const Json& sampler = jsonAnimation["samplers"][static_cast<size_t>(jsonChannel["sampler"].integer())];
            Channel channel;
            channel.node = jsonChannel["target"]["node"].integer(-1);
            channel.rotation = path == "rotation";
            int count = 0, per = 0, valueCount = 0, valuePer = 0;
            channel.times = reader.floats(sampler["input"].integer(-1), count, per);
            const std::vector<float> values = reader.floats(sampler["output"].integer(-1), valueCount, valuePer);
            if (channel.node < 0 || static_cast<size_t>(channel.node) >= nodes.size() || channel.times.empty() ||
                valueCount != count || valuePer != (channel.rotation ? 4 : 3)) continue;
            for (int i = 0; i < valueCount; ++i) {
                channel.values.emplace_back(values[i * valuePer], values[i * valuePer + 1], values[i * valuePer + 2],
                                            valuePer == 4 ? values[i * valuePer + 3] : 0.0f);
            }
            animation.duration = std::max(animation.duration, channel.times.back());
            animation.channels.push_back(std::move(channel));
        }
        animations.push_back(std::move(animation));
    }

    size_t vertices = 0;
    for (const Mesh& mesh : meshes) vertices += mesh.positions.size();
    std::cout << "[Model] " << path << ": " << meshes.size() << " meshes, " << vertices << " vertices, " << skinJoints.size()
              << " joints, " << animations.size() << " animations, " << images.size() << " images" << std::endl;
    return !meshes.empty();
}

int GltfModel::findNode(const std::string& name) const {
    for (size_t i = 0; i < nodes.size(); ++i) {
        if (nodes[i].name == name) return static_cast<int>(i);
    }
    return -1;
}

int GltfModel::findAnimation(const std::string& nameEnding) const {
    for (size_t i = 0; i < animations.size(); ++i) {
        const std::string& name = animations[i].name;
        if (name.size() >= nameEnding.size() && name.compare(name.size() - nameEnding.size(), nameEnding.size(), nameEnding) == 0) return static_cast<int>(i);
    }
    return -1;
}

GltfModel::Pose GltfModel::restPose() const {
    Pose pose;
    for (const Node& node : nodes) {
        pose.translations.push_back(node.translation);
        pose.rotations.push_back(node.rotation);
    }
    return pose;
}

GltfModel::Pose GltfModel::samplePose(const int index, float time, const bool loop) const {
    Pose pose = restPose();
    if (index < 0 || static_cast<size_t>(index) >= animations.size()) return pose;
    const Animation& animation = animations[static_cast<size_t>(index)];
    if (animation.duration > 0.0f) time = loop ? std::fmod(std::max(time, 0.0f), animation.duration) : std::clamp(time, 0.0f, animation.duration);
    for (const Channel& channel : animation.channels) {
        // The keyframes around the time.
        const auto next = std::upper_bound(channel.times.begin(), channel.times.end(), time);
        size_t b = static_cast<size_t>(next - channel.times.begin());
        size_t a = b == 0 ? 0 : b - 1;
        if (b >= channel.times.size()) b = channel.times.size() - 1;
        const float span = channel.times[b] - channel.times[a];
        const float t = span > 0.0f ? std::clamp((time - channel.times[a]) / span, 0.0f, 1.0f) : 0.0f;
        const glm::vec4 va = channel.values[a], vb = channel.values[b];
        if (channel.rotation) {
            pose.rotations[static_cast<size_t>(channel.node)] = glm::normalize(glm::slerp(glm::quat(va.w, va.x, va.y, va.z), glm::quat(vb.w, vb.x, vb.y, vb.z), t));
        } else {
            pose.translations[static_cast<size_t>(channel.node)] = glm::mix(glm::vec3(va), glm::vec3(vb), t);
        }
    }
    return pose;
}

GltfModel::Pose GltfModel::blend(const Pose& a, const Pose& b, const float t) {
    Pose out = a;
    for (size_t i = 0; i < out.translations.size() && i < b.translations.size(); ++i) {
        out.translations[i] = glm::mix(a.translations[i], b.translations[i], t);
        out.rotations[i] = glm::normalize(glm::slerp(a.rotations[i], b.rotations[i], t));
    }
    return out;
}

std::vector<glm::mat4> GltfModel::globalTransforms(const Pose& pose) const {
    std::vector<glm::mat4> globals(nodes.size(), glm::mat4(1.0f));
    std::vector<bool> done(nodes.size(), false);
    // Parents are usually listed first, but don't rely on it.
    std::vector<int> stack;
    for (size_t i = 0; i < nodes.size(); ++i) {
        for (int n = static_cast<int>(i); n >= 0 && !done[static_cast<size_t>(n)]; n = nodes[static_cast<size_t>(n)].parent) stack.push_back(n);
        while (!stack.empty()) {
            const auto n = static_cast<size_t>(stack.back());
            stack.pop_back();
            const Node& node = nodes[n];
            const glm::mat4 local = node.hasMatrix ? node.matrix
                : glm::translate(glm::mat4(1.0f), pose.translations[n]) * glm::mat4_cast(pose.rotations[n]) * glm::scale(glm::mat4(1.0f), node.scale);
            globals[n] = node.parent >= 0 ? globals[static_cast<size_t>(node.parent)] * local : local;
            done[n] = true;
        }
    }
    return globals;
}

void GltfModel::skin(const Mesh& mesh, const std::vector<glm::mat4>& globals,
                     std::vector<glm::vec3>& positions, std::vector<glm::vec3>& normals) const {
    std::vector<glm::mat4> jointMatrices(skinJoints.size());
    for (size_t j = 0; j < skinJoints.size(); ++j) {
        const int node = skinJoints[j];
        jointMatrices[j] = (node >= 0 && static_cast<size_t>(node) < globals.size() ? globals[static_cast<size_t>(node)] : glm::mat4(1.0f)) * inverseBind[j];
    }
    const size_t count = mesh.positions.size();
    positions.resize(count);
    normals.resize(count);
    for (size_t i = 0; i < count; ++i) {
        glm::mat4 m(0.0f);
        const glm::vec4 w = mesh.weights[i];
        const float total = w.x + w.y + w.z + w.w;
        if (total <= 0.0f || jointMatrices.empty()) {
            m = glm::mat4(1.0f);
        } else {
            for (int k = 0; k < 4; ++k) {
                const size_t joint = std::min<size_t>(mesh.joints[i][k], jointMatrices.size() - 1);
                if (w[k] > 0.0f) m += jointMatrices[joint] * (w[k] / total);
            }
        }
        positions[i] = glm::vec3(m * glm::vec4(mesh.positions[i], 1.0f));
        normals[i] = glm::normalize(glm::mat3(m) * mesh.normals[i]);
    }
}
