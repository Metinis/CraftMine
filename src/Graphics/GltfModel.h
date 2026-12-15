#pragma once
// A skinned, animated model from a binary glTF (.glb) file: meshes, one skin, animations and the
// diffuse images. Animation and skinning run on the CPU.
#include <array>
#include <string>
#include <vector>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_precision.hpp>

class GltfModel {
public:
    struct Mesh {
        std::vector<glm::vec3> positions;
        std::vector<glm::vec3> normals;
        std::vector<glm::vec2> uvs;
        std::vector<glm::u16vec4> joints; // indices into the skin's joints
        std::vector<glm::vec4> weights;
        std::vector<uint32_t> indices;
        int material = 0;
    };
    struct Image {
        int width = 0, height = 0;
        std::vector<unsigned char> rgba;
    };
    struct Node {
        std::string name;
        int parent = -1;
        glm::vec3 translation{0.0f};
        glm::quat rotation{1.0f, 0.0f, 0.0f, 0.0f};
        glm::vec3 scale{1.0f};
        bool hasMatrix = false;
        glm::mat4 matrix{1.0f};
    };
    struct Channel {
        int node = -1;
        bool rotation = false; // else translation (scale channels are ignored)
        std::vector<float> times;
        std::vector<glm::vec4> values; // xyz translation, or quaternion xyzw
    };
    struct Animation {
        std::string name;
        float duration = 0.0f;
        std::vector<Channel> channels;
    };
    // Local transforms of all nodes.
    struct Pose {
        std::vector<glm::vec3> translations;
        std::vector<glm::quat> rotations;
    };

    bool load(const std::string& path);

    std::vector<Mesh> meshes;
    std::vector<Image> images;             // decoded diffuse images
    std::vector<int> materialImage;         // image of each material's diffuse texture, -1 = none
    std::vector<Node> nodes;
    std::vector<int> skinJoints;            // node per joint
    std::vector<glm::mat4> inverseBind;
    std::vector<Animation> animations;

    int findNode(const std::string& name) const;
    int findAnimation(const std::string& nameEnding) const; // e.g. "Fire" matches "Armature|FPS_Pistol_Fire"

    Pose restPose() const;
    // The pose at `time` seconds, looping if `loop`.
    Pose samplePose(int animation, float time, bool loop) const;
    static Pose blend(const Pose& a, const Pose& b, float t); // t = 0: a, 1: b
    std::vector<glm::mat4> globalTransforms(const Pose& pose) const;

    // Skinned positions and normals of a mesh, for the global transforms of a pose.
    void skin(const Mesh& mesh, const std::vector<glm::mat4>& globals,
              std::vector<glm::vec3>& positions, std::vector<glm::vec3>& normals) const;
};
