#include "screen.h"

#include <algorithm>
#include <android/log.h>

namespace emu {
namespace {

const char* const kVertex = R"(#version 300 es
out vec2 at;
void main() {
    vec2 corner = vec2(gl_VertexID & 1, gl_VertexID >> 1);
    at = vec2(corner.x, 1.0 - corner.y);
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
})";
// Pixels stay sharp, only their edges are smoothed over one pixel of the phone. So text keeps an even look at any size.
const char* const kFragment = R"(#version 300 es
precision highp float;
uniform sampler2D picture;
uniform vec2 size;   // of the picture in pixels
uniform vec2 scale;  // phone pixels per picture pixel
in vec2 at;
out vec4 color;
void main() {
    vec2 p = at * size, middle = floor(p) + 0.5, d = p - middle, zoom = max(scale, 1.0);
    vec2 q = middle + sign(d) * clamp((abs(d) - 0.5) * zoom + 0.5, 0.0, 0.5);
    color = vec4(texture(picture, q / size).rgb, 1.0);
})";

GLuint shader(GLenum kind, const char* text) {
    const GLuint s = glCreateShader(kind);
    glShaderSource(s, 1, &text, nullptr);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1000] = "";
        glGetShaderInfoLog(s, sizeof log, nullptr, log);
        __android_log_print(ANDROID_LOG_ERROR, "EMU386", "shader: %s", log);
    }
    return s;
}

}  // namespace

void Screen::create() {
    program_ = glCreateProgram();
    glAttachShader(program_, shader(GL_VERTEX_SHADER, kVertex));
    glAttachShader(program_, shader(GL_FRAGMENT_SHADER, kFragment));
    glLinkProgram(program_);
    size_ = glGetUniformLocation(program_, "size");
    scale_ = glGetUniformLocation(program_, "scale");
    glGenTextures(1, &texture_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    for (const auto& [name, value] : {std::pair{GL_TEXTURE_MIN_FILTER, GL_LINEAR}, {GL_TEXTURE_MAG_FILTER, GL_LINEAR},
                                      {GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE}, {GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE}})
        glTexParameteri(GL_TEXTURE_2D, GLenum(name), value);
    width_ = height_ = 0;
    if (frame_.width) {  // the last picture again, for example after the phone was turned
        width_ = frame_.width;
        height_ = frame_.height;
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, width_, height_, 0, GL_RGB, GL_UNSIGNED_BYTE, frame_.rgb.data());
    }
}

void Screen::forget() {
    frame_ = {};
    width_ = height_ = 0;
    number_ = 0;
}

void Screen::upload(Runner& runner) {
    uint64_t time = 0;
    if (!runner.picture(picture_, time, number_)) return;
    picture_.render(frame_, time);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (frame_.width != width_ || frame_.height != height_) {
        width_ = frame_.width;
        height_ = frame_.height;
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, width_, height_, 0, GL_RGB, GL_UNSIGNED_BYTE, frame_.rgb.data());
    } else {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width_, height_, GL_RGB, GL_UNSIGNED_BYTE, frame_.rgb.data());
    }
}

void Screen::draw(Runner* runner, int width, int height) {
    if (runner) upload(*runner);
    glViewport(0, 0, width, height);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    if (!width_ || !height_) return;
    // Every VGA mode fills a 4:3 monitor, whatever the number of its pixels is.
    const int w = std::min(width, height * 4 / 3), h = std::min(height, width * 3 / 4);
    glViewport((width - w) / 2, (height - h) / 2, w, h);
    glUseProgram(program_);
    glBindTexture(GL_TEXTURE_2D, texture_);
    glUniform2f(size_, float(width_), float(height_));
    glUniform2f(scale_, float(w) / float(width_), float(h) / float(height_));
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

}  // namespace emu
