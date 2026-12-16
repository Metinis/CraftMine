#pragma once

#include <memory>
#include <string>
#include <vector>

// A texture loaded from PNG(s). A texture built from several files is a 2D array
// texture (used for the animated terrain atlas); `layer` selects the frame.
class Texture
{
public:
    explicit Texture(const char* fileLocation);
    explicit Texture(const std::string& fileLocation) : Texture(fileLocation.c_str()) {}
    explicit Texture(const std::vector<std::string>& layerFiles);
    // `isArray`: a 2D array texture of one layer, for shaders that sample with a layer.
    Texture(const unsigned char* rgba, int width, int height, bool isArray = false);

    void setLayer(int layer);
    int layer() const { return currentLayer; }
    int layerCount() const { return layers; }
    bool isArray() const { return array; }
    int width() const { return w; }
    int height() const { return h; }

    // Extended by the backends (see Render/Backend.h).
    struct Impl { virtual ~Impl() = default; };
    std::shared_ptr<Impl> impl;

private:
    Texture(const std::vector<std::string>& files, bool isArray);

    int w = 0;
    int h = 0;
    int layers = 1;
    int currentLayer = 0;
    bool array = false;
};
