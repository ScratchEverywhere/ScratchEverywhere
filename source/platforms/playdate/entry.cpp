#include <playdate.hpp>

extern "C" {
PlaydateAPI *se_pd = nullptr;
}

static int update(void *) {
    static bool first = true;
    if (first) {
        first = false;
        se_pd->system->logToConsole("[se] first update");
    }
    se_pd->graphics->clear(kColorWhite);
    se_pd->graphics->drawText("Scratch Everywhere!", 19, kASCIIEncoding, 8, 8);
    return 1;
}

extern "C" int eventHandler(PlaydateAPI *playdate, PDSystemEvent event, uint32_t arg) {
    (void)arg;
    switch (event) {
    case kEventInit:
        se_pd = playdate;
        playdate->system->logToConsole("[se] kEventInit (static constructors have run)");
        playdate->system->setUpdateCallback(update, nullptr);
        break;
    default:
        break;
    }
    return 0;
}
