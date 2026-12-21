#ifndef RENDERER_LIMITS_H
#define RENDERER_LIMITS_H

#include <stdint.h>
#include "hearth_sdk.h"

int install_renderer_limits(uint8_t *image, const HearthCallHookApiV1 *calls,
                            const HearthHooksApiV1 *hooks, HearthLogFn log);
void remove_renderer_limits(const HearthHooksApiV1 *hooks);

#endif
