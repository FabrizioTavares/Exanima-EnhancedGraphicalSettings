#ifndef PROCEDURAL_SKY_H
#define PROCEDURAL_SKY_H

#include <stdint.h>
#include <windows.h>
#include "hearth_sdk.h"

int install_procedural_sky(uint8_t *image, const HearthCallHookApiV1 *calls,
                           const HearthHooksApiV1 *hooks, HearthLogFn log);
void configure_procedural_sky(int enabled, int match_fog);
void remove_procedural_sky(const HearthHooksApiV1 *hooks);
int outdoor_fog_rgb(void *scene, void *viewport, LONG *rgb);

#endif
