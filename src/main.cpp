#include <cmath>
#include <cstdlib>
#include <iostream>
#include <vector>
#include <limits>
#include "tgaimage.h"
#include "vec.h"
#include "model.h"
#include "gl.h"

constexpr TGAColor white  = {255, 255, 255, 255}; // attention, BGRA order
constexpr TGAColor green  = {  0, 255,   0, 255};
constexpr TGAColor red    = {  0,   0, 255, 255};
constexpr TGAColor blue   = {255, 128,  64, 255};
constexpr TGAColor yellow = {  0, 200, 255, 255};

constexpr std::size_t width  = 800;
constexpr std::size_t height = 800;
constexpr std::size_t shadow_width  = 8000;
constexpr std::size_t shadow_height = 8000;

template<std::integral N>
double binpow(double a, N b) {
    if (a == 0.0 || a == 1.0) return a;
    if (b == 0) return 1.0;
    double res = 1;
    while (b > 0) {
        if (b & 1)
            res *= a;
        a *= a;
        b >>= 1;
    }
    return res;
}

struct BlankShader : IShader {
    BlankShader(const Model& m, const gl::Context& g) : model(m), gl(g) {}

    virtual Vec4 vertex(const int faceIndex, const int vertIndex) {
        Vec4 v_eye = gl.transformToEye(model.getVertex(faceIndex, vertIndex));
        return gl.transformToClip(v_eye);
    }

    virtual std::pair<bool, TGAColor> fragment(const Vec3& bar) const {
        return {false, {255, 255, 255, 255}};
    }

    const Model& model;
    const gl::Context& gl;
};

struct PhongShader : IShader {
    PhongShader(const Model& m, const gl::Context& g, const Vec3& l) : model(m), gl(g) {
        light = normalized(gl.transformToEye(Vec4(l.x, l.y, l.z, 0.0)));
    }

    virtual Vec4 vertex(const int faceIndex, const int vertIndex, const int triIndex) {
        // UV coordinates, normals and vertices are stored in eye coordinates
        varying_uv[triIndex] = model.getTexture(faceIndex, vertIndex);
        varying_normals[triIndex] = normalized(gl.transformNormal(model.getNormal(faceIndex, vertIndex)));
        Vec4 v_eye = gl.transformToEye(model.getVertex(faceIndex, vertIndex));
        triangle[triIndex] = v_eye;
        return gl.transformToClip(v_eye);
    }

    virtual std::pair<bool, TGAColor> fragment(const Vec3& bar) const {
        Vec3 uv = bar[0] * varying_uv[0] + bar[1] * varying_uv[1] + bar[2] * varying_uv[2];
        Vec4 edge1 = triangle[1] - triangle[0];
        Vec4 edge2 = triangle[2] - triangle[0];
        Vec2 u1 = varying_uv[1].xy() - varying_uv[0].xy();
        Vec2 u2 = varying_uv[2].xy() - varying_uv[0].xy();
        Mat<4, 2> E = transpose(Mat<2, 4>({edge1, edge2}));
        Mat2      U = transpose(Mat2({u1, u2}));
        Mat<2, 4> M;
        if (determinant(U) != 0.0)
            M = transpose(E * inverse(U));
        Mat4 D = {
            normalized(M[0]),
            normalized(M[1]),
            normalized(varying_normals[0] * bar[0] + varying_normals[1] * bar[1] + varying_normals[2] * bar[2]),
            {0.0, 0.0, 0.0, 1.0}
        };
        Vec4 normal = normalized(transpose(D) * model.getNormal(uv));

        Vec4 reflected = 2 * dot(normal, light) * normal - light;
        TGAColor fragColor = model.getDiffuse(uv);
        double ambient = 0.4;
        double diffuse = std::max(0.0, dot(normal, light));
        double specular = (0.5 + 2.0 * model.getSpec(uv)[0]/255.0) * binpow(std::max(0.0, reflected.z), 35);
        for (int i = 0; i < 3; i++)
            fragColor[i] = std::min<int>(255, fragColor[i] * (ambient + diffuse + specular));
        return {false, fragColor};
    }

    const Model& model;
    const gl::Context& gl;
    TGAColor color {};
    Vec4 light {};                      // direction of light in eye coordinates
    std::array<Vec4, 3> triangle {};    // Triangle primitve in eye coordinates
    std::array<Vec3, 3> varying_uv {};  // UV coordinates of the points of the triangle
    std::array<Vec4, 3> varying_normals {};
};

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: ./renderer <obj file>\n";
        return 1;
    }
    TGAImage framebuffer(width, height, TGAImage::RGB, {177, 195, 209, 255});
    CameraContext camera {};
    camera.x = width/16, camera.y = height/16, camera.w = width*7/8, camera.h = width*7/8;
    camera.eye    = {-1.0, 0.0, 2.0};
    camera.center = {0.0, 0.0, 0.0};
    camera.up     = {0.0, 1.0, 0.0};
    camera.distance = modulus(camera.eye - camera.center);
    Vec3 light {1.0, 1.0, 1.0};

    gl::Context gl(camera, width, height);

    for (int m = 1; m < argc; m++) {
        try {
            Model model(argv[m]);
            PhongShader shader(model, gl, light);
            for (std::size_t i = 0; i < model.getFaceCount(); i++) {
                Triangle clip {};
                for (std::size_t j = 0; j < model.getVertexCount(i)-2; j++) {
                    clip[0] = shader.vertex(i, 0  , 0);
                    clip[1] = shader.vertex(i, j+1, 1);
                    clip[2] = shader.vertex(i, j+2, 2);
                    gl.rasterize(clip, shader, framebuffer);
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << '\n';
            return 1;
        }
    }

    framebuffer.write_tga_file("framebuffer.tga");
    Mat4 M = inverse(gl.getObjectToScreenMatrix());
    const std::vector<double> zbuffer = { gl.getZbuffer() };

    // shadow mapping pass
    TGAImage shadowmap(shadow_width, shadow_height, TGAImage::RGB, {177, 195, 209, 255});
    std::vector<bool> mask(width * height, false);
    camera.x = shadow_width/16, camera.y = shadow_height/16, camera.w = shadow_width*7/8, camera.h = shadow_height*7/8;
    camera.eye = light;
    camera.distance = modulus(camera.eye - camera.center);
    gl.init_zbuffer(shadow_width, shadow_height);
    gl.lookat(camera.eye, camera.center, camera.up);
    gl.init_perspective(camera.distance);
    gl.init_viewport(camera.x, camera.y, camera.w, camera.h);

    for (int m = 1; m < argc; m++) {
        try {
            Model model(argv[m]);
            BlankShader shader(model, gl);
            for (std::size_t i = 0; i < model.getFaceCount(); i++) {
                Triangle clip {};
                for (std::size_t j = 0; j < model.getVertexCount(i)-2; j++) {
                    clip[0] = shader.vertex(i, 0);
                    clip[1] = shader.vertex(i, j+1);
                    clip[2] = shader.vertex(i, j+2);
                    gl.rasterize(clip, shader, shadowmap);
                }
            }
        } catch (const std::exception& e) {
            std::cerr << "Error: " << e.what() << '\n';
            return 1;
        }
    }

    // post-processing
    Mat4 N = gl.getObjectToScreenMatrix();
    for (std::size_t x = 0; x < width; x++) {
        for (std::size_t y = 0; y < height; y++) {
            double z = zbuffer[x + y*width];
            Vec4 fragment  = M * Vec4(x, y, z, 1.0);
            Vec4 lightFrag = N * fragment;
            lightFrag = lightFrag / lightFrag.w;
            bool lit = 
                (fragment.z < -100.0)                                                                                 ||          // it is in background
                (lightFrag.x < 0 || lightFrag.x >= shadow_width) || (lightFrag.y < 0 || lightFrag.y >= shadow_height) ||          // it is out of bounds
                (lightFrag.z > gl.getDepth(static_cast<int>(lightFrag.x) + static_cast<int>(lightFrag.y) * shadow_width) - 0.03); // it is lit
            mask[x + y*width] = lit;
        }
    }

    for (std::size_t x = 0; x < width; x++) {
        for (std::size_t y = 0; y < height; y++) {
            if (mask[x + y*width]) continue;
            TGAColor color = framebuffer.get(x, y);
            Vec3 a = Vec3(color[0], color[1], color[2]);
            if (modulus(a) < 80.0) continue;
            a = normalized(a) * 80.0;
            framebuffer.set(x, y, { static_cast<unsigned char>(a[0]), static_cast<unsigned char>(a[1]), static_cast<unsigned char>(a[2]), 255 });
        }
    }
    framebuffer.write_tga_file("shadow.tga");

    return 0;
}