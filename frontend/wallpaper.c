#include "wallpaper.h"
#include <string.h>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_ONLY_PNG
#define STBI_ONLY_BMP
#define STBI_ONLY_TGA
#define STBI_ONLY_GIF
#define STBI_MALLOC SDL_malloc
#define STBI_REALLOC SDL_realloc
#define STBI_FREE SDL_free
#if defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#endif
#include "../vendor/stb/stb_image.h"
#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

bool picture(const char *name) {
    static const char *const kinds[]={".png",".jpg",".jpeg",".bmp",".tga",".gif"};
    const char *dot=strrchr(name,'.');
    for (size_t i=0;dot && i<SDL_arraysize(kinds);i++) if (!SDL_strcasecmp(dot,kinds[i])) return true;
    return false;
}

SDL_Texture *load_picture(SDL_Renderer *renderer, const char *path) {
    size_t size=0;
    void *bytes=SDL_LoadFile(path,&size);
    if (!bytes) return NULL;
    int w,h,channels;
    stbi_uc *pixels=stbi_load_from_memory(bytes,(int)size,&w,&h,&channels,4);
    SDL_free(bytes);
    if (!pixels) { SDL_SetError("%s is not an image ge can read.",path); return NULL; }
    SDL_Surface *surface=SDL_CreateSurfaceFrom(w,h,SDL_PIXELFORMAT_RGBA32,pixels,w*4);
    SDL_Texture *texture=surface ? SDL_CreateTextureFromSurface(renderer,surface) : NULL;
    SDL_DestroySurface(surface);
    stbi_image_free(pixels);
    return texture;
}

static SDL_EnumerationResult SDLCALL collect(void *data, const char *dir, const char *name) {
    Backdrop *b=data;
    if (!picture(name)) return SDL_ENUM_CONTINUE;
    char **grown=SDL_realloc(b->files,(b->count+1)*sizeof *grown);
    if (!grown) return SDL_ENUM_FAILURE;
    b->files=grown;
    if (SDL_asprintf(&b->files[b->count],"%s%s",dir,name)>=0) b->count++;
    return SDL_ENUM_CONTINUE;
}

static int by_name(const void *a, const void *b) {
    return SDL_strcasecmp(*(char *const *)a,*(char *const *)b);
}

static void shuffle(Backdrop *b) {
    for (int i=b->count-1;i>0;i--) {
        int j=SDL_rand(i+1);
        char *swap=b->files[i]; b->files[i]=b->files[j]; b->files[j]=swap;
    }
}

void backdrop_clear(Backdrop *b) {
    for (int i=0;i<b->count;i++) SDL_free(b->files[i]);
    SDL_free(b->files);
    if (b->now) SDL_DestroyTexture(b->now);
    if (b->before) SDL_DestroyTexture(b->before);
    *b=(Backdrop){0};
}

static bool same(const Wallpaper *a, const Wallpaper *b) {
    return !strcmp(a->path,b->path) && a->fit==b->fit && a->opacity==b->opacity && a->tint==b->tint &&
           a->interval==b->interval && a->shuffle==b->shuffle && a->transition==b->transition &&
           a->duration==b->duration;
}

// Show the image at index, or the next one that loads.
static bool show(Backdrop *b, SDL_Renderer *renderer, int index) {
    for (int tries=0;tries<b->count;tries++,index=(index+1)%b->count) {
        SDL_Texture *next=load_picture(renderer,b->files[index]);
        if (!next) continue;
        SDL_DestroyTexture(b->before);
        b->before=b->now;
        b->now=next;
        b->index=index;
        b->shown=SDL_GetTicks();
        return true;
    }
    return false;
}

// Reloads only when the settings change, so F5 keeps the slideshow where it is.
static bool load_backdrop(Backdrop *b, SDL_Renderer *renderer, const Wallpaper *settings) {
    b->settings=*settings;
    if (!*settings->path) return true;
    const char *path=settings->path;
    char *full=NULL;
    bool relative=path[0]!='/' && path[0]!='\\' && path[1]!=':';
    if (relative && SDL_asprintf(&full,"%s%s",SDL_GetBasePath(),path)>=0) path=full;
    SDL_PathInfo info;
    bool ok=SDL_GetPathInfo(path,&info);
    if (!ok) SDL_SetError("Background not found: %s",path);
    else if (info.type==SDL_PATHTYPE_DIRECTORY) {
        char *dir=NULL;
        size_t n=strlen(path);
        ok=SDL_asprintf(&dir,"%s%s",path,path[n-1]=='/' || path[n-1]=='\\' ? "" : "/")>=0 &&
           SDL_EnumerateDirectory(dir,collect,b);
        SDL_free(dir);
        if (ok && !b->count) ok=SDL_SetError("No images in %s",path);
        if (ok) qsort(b->files,b->count,sizeof *b->files,by_name);
        if (ok && settings->shuffle) shuffle(b);
    } else if ((b->files=SDL_malloc(sizeof *b->files)) && (b->files[0]=SDL_strdup(path))) b->count=1;
    SDL_free(full);
    if (ok) ok=show(b,renderer,0);
    return ok;
}

bool backdrop_set(Backdrop *b, SDL_Renderer *renderer, const Wallpaper *settings) {
    if ((b->now || !*settings->path) && same(&b->settings,settings)) return true;
    Backdrop next={0};
    if (!load_backdrop(&next,renderer,settings)) {
        backdrop_clear(&next);
        return false;
    }
    backdrop_clear(b);
    *b=next;
    return true;
}

static float progress(const Backdrop *b) {
    if (!b->before || b->settings.transition==SHOW_NONE || b->settings.duration<=0) return 1;
    float t=(float)(SDL_GetTicks()-b->shown)/(1000*b->settings.duration);
    return SDL_clamp(t,0,1);
}

// Milliseconds until the backdrop needs drawing again, or -1 when it never does by itself.
int backdrop_wait(const Backdrop *b) {
    if (b->before) return 16;
    if (b->count<2) return -1;
    Uint64 due=b->shown+1000*(Uint64)b->settings.interval, now=SDL_GetTicks();
    return due>now ? (int)SDL_min(due-now,(Uint64)SDL_MAX_SINT32) : 0;
}

// Returns true when the picture on screen changed.
bool backdrop_tick(Backdrop *b, SDL_Renderer *renderer) {
    if (b->before) {
        if (progress(b)>=1) { SDL_DestroyTexture(b->before); b->before=NULL; }
        return true;
    }
    if (b->count<2 || backdrop_wait(b)>0) return false;
    int next=b->index+1;
    if (next==b->count) {
        next=0;
        if (b->settings.shuffle) shuffle(b);
    }
    if (!show(b,renderer,next)) { b->shown=SDL_GetTicks(); return false; }
    if (b->settings.transition==SHOW_NONE) { SDL_DestroyTexture(b->before); b->before=NULL; }
    return true;
}

static void place(SDL_Renderer *renderer, SDL_Texture *texture, const Wallpaper *s, int w, int h,
                  float shift, float alpha) {
    float tw=(float)texture->w, th=(float)texture->h, scale=1;
    SDL_FRect dst={0,0,(float)w,(float)h};
    if (s->fit==FIT_COVER) scale=SDL_max(w/tw,h/th);
    if (s->fit==FIT_CONTAIN) scale=SDL_min(w/tw,h/th);
    if (s->fit!=FIT_STRETCH && s->fit!=FIT_TILE)
        dst=(SDL_FRect){(w-tw*scale)/2,(h-th*scale)/2,tw*scale,th*scale};
    dst.x+=shift;
    SDL_SetTextureAlphaModFloat(texture,alpha);
    SDL_SetTextureColorMod(texture,(Uint8)(s->tint>>16),(Uint8)(s->tint>>8),(Uint8)s->tint);
    SDL_SetTextureBlendMode(texture,SDL_BLENDMODE_BLEND);
    if (s->fit==FIT_TILE) SDL_RenderTextureTiled(renderer,texture,NULL,1,&dst);
    else SDL_RenderTexture(renderer,texture,NULL,&dst);
}

void backdrop_draw(Backdrop *b, SDL_Renderer *renderer, int w, int h) {
    if (!b->now) return;
    const Wallpaper *s=&b->settings;
    float t=progress(b), ease=t*t*(3-2*t);
    SDL_SetRenderClipRect(renderer,NULL);
    if (b->before && s->transition==SHOW_SLIDE) {
        place(renderer,b->before,s,w,h,-w*ease,s->opacity);
        place(renderer,b->now,s,w,h,w*(1-ease),s->opacity);
        return;
    }
    if (b->before) place(renderer,b->before,s,w,h,0,s->opacity*(1-ease));
    place(renderer,b->now,s,w,h,0,s->opacity*(b->before ? ease : 1));
}
