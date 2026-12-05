#ifndef ATLANTIS_PS4_ASSETS_H
#define ATLANTIS_PS4_ASSETS_H

#define ATLANTIS_EXTERNAL_ASSETS "/data/AtlantisJVP-assets-v1"
typedef struct {
    const char *game, *images, *cue, *bin;
} AtlantisAssets;
extern const AtlantisAssets *ps4_assets;
#endif
