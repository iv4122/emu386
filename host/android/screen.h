// Draws the emulated screen with OpenGL ES 3. All functions belong to the thread that owns the OpenGL context.
#pragma once
#include <GLES3/gl3.h>

#include "machine/runner.h"

namespace emu {

class Screen {
public:
    void create();                       // for a new OpenGL context, the old one is gone
    // Fetches the newest picture, if there is one, and draws it as large as possible with the shape of an old monitor.
    void draw(Runner* runner, int width, int height);
    void forget();                       // the machine is gone: black until the next one has a picture

private:
    void upload(Runner& runner);
    GLuint program_ = 0, texture_ = 0;
    GLint size_ = -1, scale_ = -1;
    int width_ = 0, height_ = 0;         // of the texture
    VgaPicture picture_;
    Frame frame_;
    uint64_t number_ = 0;
};

}  // namespace emu
