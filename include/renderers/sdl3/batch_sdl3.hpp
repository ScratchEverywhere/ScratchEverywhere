#pragma once
#include <SDL3/SDL.h>

class SDL3Batch {
  public:
    static constexpr int maxVertices = 16384;
    static constexpr int maxIndices = (maxVertices / 4) * 6;

    struct Stats {
        int drawCalls = 0;
        int vertices = 0;
    };

    static void init(SDL_Renderer *renderer);
    static void shutdown();

    static void setTarget(SDL_Texture *target);
    static SDL_Texture *getTarget();

    static void bindTarget();

    static void flush();

    static void flushIfUsing(SDL_Texture *texture);
    static void textureDestroyed(SDL_Texture *texture);

    static void clear(SDL_Texture *target, Uint8 r, Uint8 g, Uint8 b, Uint8 a);

    static void addQuad(SDL_Texture *texture, SDL_BlendMode blend, const SDL_FPoint pos[4], const SDL_FPoint uv[4], SDL_FColor color);

    static void addRect(SDL_Texture *texture, SDL_BlendMode blend, const SDL_FRect &dst, const SDL_FRect &uv, SDL_FColor color);
    static void addFilledRect(const SDL_FRect &dst, SDL_FColor color, SDL_BlendMode blend = SDL_BLENDMODE_BLEND);
    static void addTriangle(SDL_Texture *texture, SDL_BlendMode blend, const SDL_Vertex &a, const SDL_Vertex &b, const SDL_Vertex &c);

  private:
    static void prepare(SDL_Texture *texture, SDL_BlendMode blend, int vertexCount, int indexCount);
};