#include "icons.h"
#include "rank_icons.h"

const lv_img_dsc_t *iconGet(int tier, int size) {
    return builtinRankIcon(tier, size);
}
