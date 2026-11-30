#include "guide.h"
#include "mod_files.h"
#include "../common/log.h"

#include <windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace dcvr
{
    namespace
    {
        // ---- Layout (texture pixels) ----
        const int kHeadH = 64, kFootH = 40, kMargin = 28, kGap = 12, kIndent = 26;
        const int kTop = kHeadH + 14, kBottom = kGuideTexH - kFootH - 8;
        const int kTextW = kGuideTexW - 2 * kMargin;

        enum Kind
        {
            KChapter,
            KRoom,
            KQuote,
            KItem,
            KImage,
            KText
        };
        struct Block
        {
            Kind kind;
            std::string text;     // the text, or the picture's file
            HBITMAP bmp = nullptr;
            int w = 0, h = 0;     // a picture's size on the page
        };
        struct Page
        {
            int first, count;     // its blocks
            int chapter;
        };

        bool g_tried = false, g_ok = false;
        std::vector<Block> g_blocks;
        std::vector<Page> g_pages;
        std::vector<int> g_chapterBlock, g_chapterPage;
        int g_page = 0, g_painted = -1;

        HDC g_dc = nullptr;
        HBITMAP g_canvas = nullptr;
        uint32_t* g_px = nullptr;
        HFONT g_font = nullptr, g_bold = nullptr, g_title = nullptr;

        HFONT FontOf(Kind k)
        {
            return k == KRoom ? g_bold : g_font;
        }

        int Left(Kind k)
        {
            return kMargin + (k == KQuote || k == KItem ? kIndent : 0);
        }

        // A text block's height at the page's width.
        int Measure(const Block& b)
        {
            if (b.kind == KImage)
                return b.h;
            SelectObject(g_dc, FontOf(b.kind));
            RECT r = {Left(b.kind), 0, kMargin + kTextW, 0};
            const std::string t = b.kind == KItem ? "-  " + b.text : b.text;
            DrawTextA(g_dc, t.c_str(), -1, &r, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
            return r.bottom - r.top;
        }

        bool MakeCanvas()
        {
            BITMAPINFO bi = {};
            bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
            bi.bmiHeader.biWidth = kGuideTexW;
            bi.bmiHeader.biHeight = -kGuideTexH;  // top-down
            bi.bmiHeader.biPlanes = 1;
            bi.bmiHeader.biBitCount = 32;
            bi.bmiHeader.biCompression = BI_RGB;
            g_dc = CreateCompatibleDC(nullptr);
            g_canvas = g_dc ? CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, (void**)&g_px, nullptr, 0) : nullptr;
            if (!g_canvas || !g_px)
                return false;
            SelectObject(g_dc, g_canvas);
            g_font = CreateFontA(26, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
            g_bold = CreateFontA(27, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
            g_title = CreateFontA(32, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, "Segoe UI");
            return g_font && g_bold && g_title;
        }

        void Load()
        {
            g_tried = true;
            char path[MAX_PATH], pack[MAX_PATH];
            if (!ModFindIn("guide", "walkthrough", "guide.txt", path, sizeof(path), pack, sizeof(pack)))
                return;
            FILE* f = fopen(path, "rb");
            if (!f)
            {
                Log("guide: no guide.txt in %s", pack);
                return;
            }
            std::string all;
            char buf[4096];
            size_t n;
            while ((n = fread(buf, 1, sizeof(buf), f)) > 0 && all.size() < (4u << 20))
                all.append(buf, n);
            fclose(f);
            if (!MakeCanvas())
            {
                Log("guide: could not create its drawing surface");
                return;
            }
            // One block per line; blank lines between them.
            size_t at = 0;
            while (at < all.size())
            {
                size_t end = all.find('\n', at);
                if (end == std::string::npos)
                    end = all.size();
                std::string line = all.substr(at, end - at);
                at = end + 1;
                while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                    line.pop_back();
                if (line.empty())
                    continue;
                Block b;
                if (line.compare(0, 3, "== ") == 0)
                    b.kind = KRoom, b.text = line.substr(3);
                else if (line.compare(0, 2, "= ") == 0)
                    b.kind = KChapter, b.text = line.substr(2);
                else if (line.compare(0, 2, "> ") == 0)
                    b.kind = KQuote, b.text = line.substr(2);
                else if (line.compare(0, 2, "- ") == 0)
                    b.kind = KItem, b.text = line.substr(2);
                else if (line[0] == '@')
                {
                    b.kind = KImage;
                    b.text = line.substr(1);
                    if (b.text.find_first_of("\\/:") != std::string::npos)
                        continue;  // pictures only from beside guide.txt
                    char file[MAX_PATH];
                    snprintf(file, sizeof(file), "%s\\%s", pack, b.text.c_str());
                    b.bmp = (HBITMAP)LoadImageA(nullptr, file, IMAGE_BITMAP, 0, 0, LR_LOADFROMFILE | LR_CREATEDIBSECTION);
                    BITMAP bm = {};
                    if (!b.bmp || !GetObjectA(b.bmp, sizeof(bm), &bm) || bm.bmWidth <= 0 || bm.bmHeight == 0)
                    {
                        Log("guide: picture %s not loaded", b.text.c_str());
                        if (b.bmp)
                            DeleteObject(b.bmp);
                        continue;
                    }
                    // Twice its size where it fits (the guide's pictures are small), two to a page at most.
                    const int bh = bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight;
                    b.w = bm.bmWidth * 2 > kTextW ? kTextW : bm.bmWidth * 2;
                    b.h = bh * b.w / bm.bmWidth;
                    const int most = (kBottom - kTop - kGap) / 2;  // two to a page: the puzzles' steps
                    if (b.h > most)
                    {
                        b.w = b.w * most / b.h;
                        b.h = most;
                    }
                }
                else
                    b.kind = KText, b.text = line;
                g_blocks.push_back(b);
            }
            // Pages: a chapter starts one; a room stays with the block after it; a block that
            // does not fit goes over.
            int y = kTop, chapter = -1;
            for (int i = 0; i < (int)g_blocks.size(); ++i)
            {
                const Block& b = g_blocks[i];
                if (b.kind == KChapter)
                {
                    ++chapter;
                    g_chapterBlock.push_back(i);
                    g_chapterPage.push_back((int)g_pages.size());
                    g_pages.push_back({i, 1, chapter});
                    y = kTop + Measure(b) + kGap * 2;
                    continue;
                }
                int h = Measure(b);
                if (b.kind == KRoom && i + 1 < (int)g_blocks.size() && g_blocks[i + 1].kind != KChapter)
                    h += kGap + Measure(g_blocks[i + 1]);
                if (g_pages.empty() || (y + h > kBottom && y > kTop))
                {
                    g_pages.push_back({i, 0, chapter < 0 ? 0 : chapter});
                    y = kTop;
                }
                ++g_pages.back().count;
                y += Measure(b) + kGap;
            }
            if (g_pages.empty())
            {
                Log("guide: %s has nothing in it", path);
                return;
            }
            if (g_chapterPage.empty())
            {
                g_chapterBlock.push_back(-1);
                g_chapterPage.push_back(0);
            }
            g_ok = true;
            Log("guide: %s, %u blocks, %u pages, %u chapters", pack, (unsigned)g_blocks.size(), (unsigned)g_pages.size(),
                (unsigned)g_chapterPage.size());
        }

        void Fill(int x0, int y0, int x1, int y1, COLORREF c)
        {
            RECT r = {x0, y0, x1, y1};
            HBRUSH b = CreateSolidBrush(c);
            FillRect(g_dc, &r, b);
            DeleteObject(b);
        }

        void Paint()
        {
            const Page& p = g_pages[g_page];
            Fill(0, 0, kGuideTexW, kGuideTexH, RGB(236, 230, 214));  // paper
            Fill(0, 0, kGuideTexW, kHeadH, RGB(120, 30, 26));
            SetBkMode(g_dc, TRANSPARENT);
            char head[160];
            const int ch = p.chapter;
            snprintf(head, sizeof(head), "%s", GuideChapterName(ch));
            SelectObject(g_dc, g_title);
            SetTextColor(g_dc, RGB(255, 255, 255));
            RECT r = {kMargin, 0, kGuideTexW - 150, kHeadH};
            DrawTextA(g_dc, head, -1, &r, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            snprintf(head, sizeof(head), "%d / %d", g_page + 1, (int)g_pages.size());
            SelectObject(g_dc, g_font);
            r = {kGuideTexW - 160, 0, kGuideTexW - kMargin, kHeadH};
            DrawTextA(g_dc, head, -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
            int y = kTop;
            for (int i = p.first; i < p.first + p.count; ++i)
            {
                const Block& b = g_blocks[i];
                if (b.kind == KImage)
                {
                    HDC src = CreateCompatibleDC(g_dc);
                    HGDIOBJ old = SelectObject(src, b.bmp);
                    BITMAP bm = {};
                    GetObjectA(b.bmp, sizeof(bm), &bm);
                    SetStretchBltMode(g_dc, HALFTONE);
                    SetBrushOrgEx(g_dc, 0, 0, nullptr);
                    const int x = (kGuideTexW - b.w) / 2;
                    StretchBlt(g_dc, x, y, b.w, b.h, src, 0, 0, bm.bmWidth, bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight,
                               SRCCOPY);
                    SelectObject(src, old);
                    DeleteDC(src);
                    y += b.h + kGap;
                    continue;
                }
                const int h = Measure(b);
                COLORREF c = RGB(30, 30, 30);
                if (b.kind == KChapter)
                {
                    SelectObject(g_dc, g_title);
                    c = RGB(120, 30, 26);
                }
                else
                    SelectObject(g_dc, FontOf(b.kind));
                if (b.kind == KRoom)
                    c = RGB(120, 30, 26);
                else if (b.kind == KQuote)
                {
                    Fill(Left(b.kind) - 12, y - 2, Left(b.kind) - 6, y + h + 2, RGB(190, 120, 40));
                    c = RGB(110, 60, 0);
                }
                SetTextColor(g_dc, c);
                const std::string t = b.kind == KItem ? "-  " + b.text : b.text;
                r = {Left(b.kind), y, kMargin + kTextW, y + h};
                DrawTextA(g_dc, t.c_str(), -1, &r, DT_WORDBREAK | DT_NOPREFIX);
                y += h + (b.kind == KChapter ? kGap * 2 : kGap);
            }
            Fill(0, kGuideTexH - kFootH, kGuideTexW, kGuideTexH, RGB(210, 202, 182));
            SelectObject(g_dc, g_font);
            SetTextColor(g_dc, RGB(90, 84, 70));
            r = {kMargin, kGuideTexH - kFootH, kGuideTexW - kMargin, kGuideTexH};
            DrawTextA(g_dc, "<  touch the left half: back          touch the right half: next  >", -1, &r,
                      DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            GdiFlush();
            for (int i = 0; i < kGuideTexW * kGuideTexH; ++i)
                g_px[i] = (g_px[i] & 0x00FFFFFF) | 0xF4000000u;  // GDI writes no alpha
        }
    }

    bool GuideAvailable()
    {
        if (!g_tried)
            Load();
        return g_ok;
    }

    int GuidePageCount()
    {
        return g_ok ? (int)g_pages.size() : 0;
    }

    int GuidePage()
    {
        return g_page;
    }

    void GuideSetPage(int page)
    {
        if (!g_ok)
            return;
        const int last = (int)g_pages.size() - 1;
        g_page = page < 0 ? 0 : (page > last ? last : page);
    }

    int GuideChapterCount()
    {
        return g_ok ? (int)g_chapterPage.size() : 0;
    }

    const char* GuideChapterName(int chapter)
    {
        if (!g_ok || chapter < 0 || chapter >= (int)g_chapterBlock.size() || g_chapterBlock[chapter] < 0)
            return "Walkthrough";
        return g_blocks[g_chapterBlock[chapter]].text.c_str();
    }

    int GuideChapterOfPage(int page)
    {
        return g_ok && page >= 0 && page < (int)g_pages.size() ? g_pages[page].chapter : 0;
    }

    int GuideChapterPage(int chapter)
    {
        return g_ok && chapter >= 0 && chapter < (int)g_chapterPage.size() ? g_chapterPage[chapter] : 0;
    }

    const uint32_t* GuidePixels()
    {
        if (!GuideAvailable())
            return nullptr;
        if (g_painted != g_page)
        {
            Paint();
            g_painted = g_page;
        }
        return g_px;
    }
}
