#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <math.h>
#include <string.h>
#include <X11/X.h>
#include <X11/keysym.h>

// Include baked font atlas and stb_truetype struct definitions
#include "stb_truetype.h"
#include "font_atlas.h"

#define WIDTH 800
#define HEIGHT 600
#define FPS 60
#define SAMPLE_RATE 44100
#define CHANNELS 2
#define NEAR_CLIP 0.1f


// Framebuffer, inverse depth buffer (1/Z), and audio buffer
static uint32_t display_buffer[WIDTH * HEIGHT];
static float z_buffer[WIDTH * HEIGHT];
static int16_t audio_buffer[(SAMPLE_RATE / FPS) * CHANNELS];

// Vector and Color types
typedef struct { float x, y, z; } Vec3;
typedef struct { uint8_t r, g, b, a; } Color;

typedef struct {
    uint32_t *display;
    size_t display_width, display_height;
    int16_t *audio;
    size_t audio_sample_rate, audio_channels, fps;
} Game_Config;

// Dynamic vertex buffers for post-clipping triangles
#define MAX_VERTICES 65536
static Vec3 render_verts[MAX_VERTICES];
static Color render_colors[MAX_VERTICES];
static size_t render_count = 0;

// Camera, global sun direction, and object rotation state
static Vec3 cam_pos = {0.0f, 0.0f, -3.0f};
static Vec3 sun_dir = {-0.577f, -0.577f, -0.577f}; // Normalized diagonal sunlight vector
static float obj_angle = 0.0f;

// --- 3D Vector Math Functions ---

// Subtracts vector b from vector a
static inline Vec3 vec3_sub(Vec3 a, Vec3 b) {
    return (Vec3){a.x - b.x, a.y - b.y, a.z - b.z};
}

// Computes the dot product of two 3D vectors (used for lighting angles)
static inline float vec3_dot(Vec3 a, Vec3 b) {
    return a.x * b.x + a.y * b.y + a.z * b.z;
}

// Computes the cross product of two 3D vectors (used to find surface normals)
static inline Vec3 vec3_cross(Vec3 a, Vec3 b) {
    return (Vec3){
        a.y * b.z - a.z * b.y,
        a.z * b.x - a.x * b.z,
        a.x * b.y - a.y * b.x
    };
}

// Normalizes a 3D vector to unit length (length = 1.0)
static inline Vec3 vec3_norm(Vec3 v) {
    float len = sqrtf(vec3_dot(v, v));
    if (len < 1e-6f) return (Vec3){0, 0, 0};
    return (Vec3){v.x / len, v.y / len, v.z / len};
}

// Reflects an incident vector around a surface normal (used for specular highlights)
static inline Vec3 vec3_reflect(Vec3 incident, Vec3 normal) {
    float d = 2.0f * vec3_dot(normal, incident);
    return vec3_norm((Vec3){
        incident.x - d * normal.x,
        incident.y - d * normal.y,
        incident.z - d * normal.z
    });
}

// Linearly interpolates between two RGBA colors by factor t [0.0, 1.0]
static inline Color color_lerp(Color a, Color b, float t) {
    if (t < 0.0f) t = 0.0f;
    if (t > 1.0f) t = 1.0f;
    return (Color){
        (uint8_t)(a.r + (b.r - a.r) * t),
        (uint8_t)(a.g + (b.g - a.g) * t),
        (uint8_t)(a.b + (b.b - a.b) * t),
        255
    };
}

// --- Near Clipping Plane Functions ---

// Finds the intersection point between a line segment (p1->p2) and the Z near clipping plane
static Vec3 clip_line(Vec3 p1, Vec3 p2, float z_plane, float *t_out) {
    float dz = p2.z - p1.z;
    float t = (z_plane - p1.z) / dz;
    if (t_out) *t_out = t;
    return (Vec3){
        p1.x + (p2.x - p1.x) * t,
        p1.y + (p2.y - p1.y) * t,
        z_plane
    };
}

// Appends a single vertex and its color to the render queue
static void push_vertex(Vec3 v, Color c) {
    if (render_count < MAX_VERTICES) {
        render_verts[render_count] = v;
        render_colors[render_count] = c;
        render_count++;
    }
}

// Applies Phong lighting (Diffuse + Specular) and clips triangles against the near plane
void push_triangle(Vec3 v1, Vec3 v2, Vec3 v3, Color base_color) {
    // 1. Compute surface normal using cross product
    Vec3 normal = vec3_norm(vec3_cross(vec3_sub(v2, v1), vec3_sub(v3, v1)));

    // 2. Compute Diffuse lighting (clamped to 0.25 for ambient minimum brightness)
    float diff = vec3_dot(normal, sun_dir);
    if (diff < 0.25f) diff = 0.25f;
    Color lit_color = color_lerp((Color){0, 0, 0, 255}, base_color, diff);

    // 3. Compute Specular reflection highlight
    Vec3 view_dir = {0.0f, 0.0f, 1.0f};
    Vec3 refl = vec3_reflect(sun_dir, normal);
    float spec = -vec3_dot(view_dir, refl);
    if (spec > 0.0f) {
        spec = spec * spec * spec * spec; // Sharpen specular highlight (power of 4)
        lit_color = color_lerp(lit_color, (Color){255, 255, 255, 255}, spec * 0.6f);
    }

    // 4. Transform vertices into camera space and apply aspect ratio correction
    float aspect = (float)HEIGHT / (float)WIDTH;
    Vec3 v[3] = { vec3_sub(v1, cam_pos), vec3_sub(v2, cam_pos), vec3_sub(v3, cam_pos) };
    for (int i = 0; i < 3; ++i) v[i].x *= aspect;

    // 5. Partition vertices into clipped (behind NEAR_CLIP) and unclipped (in front)
    int clipped[3], unclipped[3];
    int clip_n = 0, unclip_n = 0;
    for (int i = 0; i < 3; ++i) {
        if (v[i].z < NEAR_CLIP) clipped[clip_n++] = i;
        else unclipped[unclip_n++] = i;
    }

    // Handle the 3 geometric clipping cases
    if (clip_n == 0) {
        // Case 0: All vertices in front of near plane -> push triangle directly
        push_vertex(v[0], lit_color);
        push_vertex(v[1], lit_color);
        push_vertex(v[2], lit_color);
    } else if (clip_n == 1) {
        // Case 1: 1 vertex behind near plane -> split quad into 2 triangles
        Vec3 q1 = clip_line(v[clipped[0]], v[unclipped[0]], NEAR_CLIP, NULL);
        Vec3 q2 = clip_line(v[clipped[0]], v[unclipped[1]], NEAR_CLIP, NULL);
        push_vertex(v[unclipped[0]], lit_color); push_vertex(q1, lit_color); push_vertex(q2, lit_color);
        push_vertex(v[unclipped[0]], lit_color); push_vertex(q2, lit_color); push_vertex(v[unclipped[1]], lit_color);
    } else if (clip_n == 2) {
        // Case 2: 2 vertices behind near plane -> shrink into 1 smaller triangle
        Vec3 q1 = clip_line(v[clipped[0]], v[unclipped[0]], NEAR_CLIP, NULL);
        Vec3 q2 = clip_line(v[clipped[1]], v[unclipped[0]], NEAR_CLIP, NULL);
        push_vertex(q1, lit_color); push_vertex(q2, lit_color); push_vertex(v[unclipped[0]], lit_color);
    }
    // Case 3 (clip_n == 3): Entire triangle behind camera -> discard
}

// --- Software Rasterizer (Barycentric Coordinates) ---
// Projects 3D vertices onto 2D screen space and rasterizes pixels using Barycentric weights
void render_flush(void) {
    for (size_t i = 0; i < render_count; i += 3) {
        Vec3 p[3];
        // Perspective projection: divide X and Y by Z
        for (int j = 0; j < 3; ++j) {
            Vec3 v = render_verts[i + j];
            float inv_z = 1.0f / v.z;
            p[j].x = (v.x * inv_z + 1.0f) * 0.5f * WIDTH;
            p[j].y = (1.0f - v.y * inv_z) * 0.5f * HEIGHT;
            p[j].z = inv_z; // Store 1/Z for perspective-correct depth interpolation
        }

        // Compute 2D screen-space bounding box of the triangle
        int min_x = (int)fmaxf(0, fminf(p[0].x, fminf(p[1].x, p[2].x)));
        int max_x = (int)fminf(WIDTH - 1, fmaxf(p[0].x, fmaxf(p[1].x, p[2].x)));
        int min_y = (int)fmaxf(0, fminf(p[0].y, fminf(p[1].y, p[2].y)));
        int max_y = (int)fminf(HEIGHT - 1, fmaxf(p[0].y, fmaxf(p[1].y, p[2].y)));

        // [COPIED ALGORITHM]: Barycentric rasterization adapted from Tsoding's Olive.c
        // Source: https://github.com/tsoding/olive.c
        float area = (p[1].x - p[0].x) * (p[2].y - p[0].y) - (p[1].y - p[0].y) * (p[2].x - p[0].x);
        if (area >= 0.0f) continue; // Backface culling (skip triangles facing away)

        Color col = render_colors[i];
        uint32_t packed_color = ((uint32_t)col.a << 24) | ((uint32_t)col.r << 16) | ((uint32_t)col.g << 8) | (uint32_t)col.b;

        for (int y = min_y; y <= max_y; ++y) {
            for (int x = min_x; x <= max_x; ++x) {
                // Compute barycentric weights (w0, w1, w2) for pixel (x, y)
                float w0 = ((p[1].x - p[0].x) * (y - p[0].y) - (p[1].y - p[0].y) * (x - p[0].x)) / area;
                float w1 = ((p[2].x - p[1].x) * (y - p[1].y) - (p[2].y - p[1].y) * (x - p[1].x)) / area;
                float w2 = 1.0f - w0 - w1;

                // Check if pixel lies inside the triangle
                if (w0 >= 0 && w1 >= 0 && w2 >= 0) {
                    float inv_z = w0 * p[2].z + w1 * p[0].z + w2 * p[1].z;
                    size_t idx = (size_t)y * WIDTH + (size_t)x;
                    // Depth buffer (Z-Buffer) test: draw only if closer than existing pixel
                    if (inv_z > z_buffer[idx]) {
                        z_buffer[idx] = inv_z;
                        display_buffer[idx] = packed_color;
                    }
                }
            }
        }
    }
    render_count = 0; // Reset vertex buffer for the next frame
}

// --- Bitmap Text Renderer ---
// Renders anti-aliased strings onto the framebuffer using the pre-baked font atlas
void draw_text(const char *text, float pen_x, float pen_y, Color color) {
    for (size_t i = 0; text[i] != '\0'; ++i) {
        int idx = text[i] - my_font_first_char;
        if (idx < 0 || idx >= 95) continue;

        stbtt_bakedchar b = my_font_cdata[idx];
        for (int y = b.y0; y < b.y1; ++y) {
            for (int x = b.x0; x < b.x1; ++x) {
                uint8_t alpha = my_font_pixels[y * my_font_width + x];
                if (alpha == 0) continue;

                int screen_x = (int)(pen_x + b.xoff + (x - b.x0));
                int screen_y = (int)(pen_y + b.yoff + (y - b.y0));

                if (screen_x >= 0 && screen_x < WIDTH && screen_y >= 0 && screen_y < HEIGHT) {
                    // Alpha blend text color with existing framebuffer pixel
                    uint32_t bg = display_buffer[screen_y * WIDTH + screen_x];
                    Color bg_c = {(bg >> 16) & 0xFF, (bg >> 8) & 0xFF, bg & 0xFF, 255};
                    Color final_c = color_lerp(bg_c, color, alpha / 255.0f);
                    display_buffer[screen_y * WIDTH + screen_x] = (255 << 24) | (final_c.r << 16) | (final_c.g << 8) | final_c.b;
                }
            }
        }
        pen_x += b.xadvance; // Advance cursor horizontally for the next glyph
    }
}

// Initializes and returns game hardware requirements to the platform layer
Game_Config game_init(void) {
    return (Game_Config){
	
	   	
        .display = display_buffer,
        .display_width = WIDTH,
        .display_height = HEIGHT,
        .audio = audio_buffer,
        .audio_sample_rate = SAMPLE_RATE,
        .audio_channels = CHANNELS,
        .fps = FPS
    };
}

// Handles keyboard input events (WASD camera movement)
void game_key_event(KeySym key, bool pressed) {
    if (!pressed) return;
    float speed = 0.2f;
    if (key == XK_w) cam_pos.z += speed;
    if (key == XK_s) cam_pos.z -= speed;
    if (key == XK_a) cam_pos.x -= speed;
    if (key == XK_d) cam_pos.x += speed;
}

// Main per-frame update and rendering routine
void game_update(uint64_t current_fps) {

		// Add this static phase variable at the top of src/game.c
    static float audio_phase = 0.0f;

	// Inside game_update() in src/game.c, fill the stereo audio buffer with a 440Hz (A4) sine wave:
    size_t samples_per_frame = SAMPLE_RATE / FPS;
    float freq = 440.0f; // Frequency in Hz (try changing this when pressing keys!)
    for (size_t i = 0; i < samples_per_frame; ++i) {
	    // Generate sample amplitude (keep volume low: 3000 out of 32767 to protect your ears)
	    int16_t sample = (int16_t)(sinf(audio_phase) * 3000.0f);
	    audio_buffer[i * 2 + 0] = sample; // Left channel
	    audio_buffer[i * 2 + 1] = sample; // Right channel

	    audio_phase += (2.0f * 3.14159265f * freq) / (float)SAMPLE_RATE;
	    if (audio_phase >= 2.0f * 3.14159265f) audio_phase -= 2.0f * 3.14159265f;
	}
    // Clear framebuffer and reset inverse Z-buffer
    for (size_t i = 0; i < WIDTH * HEIGHT; ++i) {
        display_buffer[i] = 0xFF181818;
        z_buffer[i] = 0.0f;
    }

    // Rotate sample 3D cube around the Y-axis
    obj_angle += 0.02f;
    float c = cosf(obj_angle), s = sinf(obj_angle);

    Vec3 cube[8] = {
        {-1, -1, -1}, { 1, -1, -1}, { 1,  1, -1}, {-1,  1, -1},
        {-1, -1,  1}, { 1, -1,  1}, { 1,  1,  1}, {-1,  1,  1}
    };
    for (int i = 0; i < 8; ++i) {
        float x = cube[i].x * c - cube[i].z * s;
        float z = cube[i].x * s + cube[i].z * c;
        cube[i].x = x;
        cube[i].z = z;
    }

    // 12 triangles forming the 6 faces of the cube
    int faces[12][3] = {
        {0,1,2}, {0,2,3}, {1,5,6}, {1,6,2}, {5,4,7}, {5,7,6},
        {4,0,3}, {4,3,7}, {3,2,6}, {3,6,7}, {4,5,1}, {4,1,0}
    };

    Color cube_color = {200, 70, 70, 255};
    for (int i = 0; i < 12; ++i) {
        push_triangle(cube[faces[i][0]], cube[faces[i][1]], cube[faces[i][2]], cube_color);
    }
    
    // floor near clipping
	Color floor_color = {60, 140, 80, 255};
	push_triangle((Vec3){-10, -1.5f, -10}, (Vec3){ 10, -1.5f, -10}, (Vec3){ 10, -1.5f,  10}, floor_color);
	push_triangle((Vec3){-10, -1.5f, -10}, (Vec3){ 10, -1.5f,  10}, (Vec3){-10, -1.5f,  10}, floor_color);

    // Rasterize all queued triangles
    render_flush();

    // Render HUD text on top with live fps and screen resolution
    char hud_text[128];
    snprintf(hud_text, sizeof(hud_text), "FPS: %lu | Res: %dx%d | WASD", current_fps, WIDTH, HEIGHT);
    draw_text(hud_text, 20, 40, (Color){255, 255, 255, 255});
}
