/* GPU_Init sobre el renderer RHI/Vulkan: imagen, formas, imagen-destino, recorte -> captura con G3D_VK_SHOT */
#include "SDL_gpu.h"
#include <SDL.h>
#include <stdio.h>
void g_gpu_rhi_register(void);
int main(void) {
    SDL_Init(SDL_INIT_VIDEO); g_gpu_rhi_register();
    GPU_Target *s = GPU_Init(640, 360, 0); if (!s) { printf("GPU_Init fallo\n"); return 1; }
    SDL_Surface *sf = SDL_CreateRGBSurfaceWithFormat(0, 64, 64, 32, SDL_PIXELFORMAT_RGBA32);
    for (int y = 0; y < 64; y++) for (int x = 0; x < 64; x++) ((Uint32 *)sf->pixels)[y * 64 + x] = SDL_MapRGBA(sf->format, x * 4, y * 4, 128, 255);
    GPU_Image *im = GPU_CopyImageFromSurface(sf);
    GPU_Image *off = GPU_CreateImage(128, 128, GPU_FORMAT_RGBA); GPU_Target *ot = GPU_LoadTarget(off);
    for (int f = 0; f < 3; f++) {
        GPU_ClearRGBA(ot, 0, 0, 80, 255); GPU_RectangleFilled(ot, 10, 10, 60, 60, (SDL_Color){255, 200, 0, 255}); GPU_Blit(im, NULL, ot, 90, 90);
        GPU_ClearRGBA(s, 30, 30, 30, 255);
        GPU_Blit(im, NULL, s, 50, 50);
        GPU_BlitTransform(im, NULL, s, 200, 80, 30, 1.5f, 1.5f);
        GPU_Blit(off, NULL, s, 400, 100);
        GPU_RectangleFilled(s, 300, 200, 400, 260, (SDL_Color){255, 0, 0, 128});
        GPU_Line(s, 20, 300, 300, 340, (SDL_Color){0, 255, 0, 255});
        GPU_CircleFilled(s, 500, 280, 40, (SDL_Color){0, 128, 255, 255});
        GPU_SetClip(s, 0, 0, 100, 100); GPU_RectangleFilled(s, 0, 0, 300, 300, (SDL_Color){255, 255, 255, 255}); GPU_UnsetClip(s);
        GPU_Flip(s);
    }
    GPU_Quit(); return 0;
}
