#pragma once
// In-headset walkthrough (step 106): an optional guide made by tools/guide_convert.py from a page the
// player saved, never part of the mod: <game>\mods\guide\walkthrough\<name>\guide.txt and its pictures.
// Laid out into pages here and painted with GDI; vr_menu shows it as a panel in the room, beside the
// menu or (dcvr.ini [guide] mode 2) on its own while playing, pages turned by poking it.

#include <cstdint>

namespace dcvr
{
    bool GuideAvailable();  // loads it the first time
    int GuidePageCount();
    int GuidePage();
    void GuideSetPage(int page);  // clamped
    int GuideChapterCount();
    const char* GuideChapterName(int chapter);
    int GuideChapterOfPage(int page);
    int GuideChapterPage(int chapter);  // its first page
    // The current page's image (top row first, BGRA), painted when the page changed; null without a guide.
    const uint32_t* GuidePixels();
    const int kGuideTexW = 768, kGuideTexH = 1024;
}
