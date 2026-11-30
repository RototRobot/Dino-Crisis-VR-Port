r"""Turns a walkthrough page saved from a browser (GameFAQs, "Save page, complete") into the in-headset
guide's files.

    python tools/guide_convert.py <saved page .htm> <out folder> [first heading]

The guide belongs to its author: the files are for the person who saved the page, made on their own
computer, and never go into the mod or a release. Put them in <game>\mods\guide\walkthrough\<name>\.

Out: guide.txt (Windows-1252), one block per line, a blank line between blocks:
    = Part 1                a chapter (starts a page; the menu's Chapter list)
    == BACKYARD             a room (kept with what follows it)
    > Right, Center, Right. a quote (the guide's codes and answers)
    - text                  a list item
    @img_3.bmp              a picture, beside guide.txt
    text                    a paragraph
and img_N.bmp (24-bit, as GDI loads them) and pack.ini (its source).
The walkthrough starts at the first <h3> whose text begins with the given heading (default "Part 1") and
ends where the guide's body does.
"""
import html.parser
import os
import re
import sys
import urllib.parse

from PIL import Image

page, out = sys.argv[1], sys.argv[2]
first = sys.argv[3] if len(sys.argv) > 3 else 'Part 1'
src = open(page, encoding='utf-8', errors='replace').read()
start = src.index('<div id="faqwrap"')
base = os.path.dirname(os.path.abspath(page))


class Guide(html.parser.HTMLParser):
    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.blocks = []        # (kind, text)
        self.depth = 0          # divs open inside faqwrap
        self.on = False         # inside the walkthrough
        self.done = False
        self.kind = None        # the block being read: 'h', 'p', 'q', 'li'
        self.text = ''
        self.strong = ''        # bold text of the current paragraph
        self.quote = 0
        self.images = []

    def flush(self, kind=None):
        t = re.sub(r'[ \t\r\n]+', ' ', self.text).strip()
        if t and self.on:
            k = kind or self.kind
            if k == 'p' and self.strong and re.sub(r'\s+', ' ', self.strong).strip() == t and t.upper() == t:
                k = 'room'
            if self.quote and k == 'p':
                k = 'q'
            self.blocks.append((k, t))
        self.text = ''
        self.strong = ''

    def handle_starttag(self, tag, attrs):
        if self.done:
            return
        a = dict(attrs)
        if tag == 'div':
            self.depth += 1
        elif tag == 'h3':
            self.flush()
            self.kind = 'h'
        elif tag == 'p':
            self.flush()
            self.kind = 'p'
        elif tag == 'li':
            self.flush()
            self.kind = 'li'
        elif tag == 'br':
            self.flush()
        elif tag == 'blockquote':
            self.flush()
            self.quote += 1
        elif tag == 'strong':
            self._strongAt = len(self.text)
        elif tag == 'img' and self.on and 'src' in a:
            self.flush()
            self.blocks.append(('img', urllib.parse.unquote(html.unescape(a['src']))))

    def handle_endtag(self, tag):
        if self.done:
            return
        if tag == 'div':
            self.depth -= 1
            if self.depth <= 0:
                self.flush()
                self.done = True
        elif tag == 'h3':
            t = re.sub(r'\s+', ' ', self.text).strip()
            if not self.on and t.startswith(first):
                self.on = True
            self.flush('h')
            self.kind = 'p'
        elif tag in ('p', 'li'):
            self.flush()
        elif tag == 'blockquote':
            self.flush()
            self.quote -= 1
        elif tag == 'strong':
            self.strong += self.text[getattr(self, '_strongAt', 0):]

    def handle_data(self, data):
        if not self.done:
            self.text += data


g = Guide()
g.feed(src[start:])
os.makedirs(out, exist_ok=True)
lines, n = [], 0
for kind, t in g.blocks:
    if kind == 'img':
        path = t if os.path.isabs(t) else os.path.join(base, t)
        try:
            im = Image.open(path).convert('RGB')
        except OSError as e:
            print('picture not read: %s (%s)' % (t, e))
            continue
        n += 1
        name = 'img_%d.bmp' % n
        im.save(os.path.join(out, name), 'BMP')
        lines.append('@' + name)
        continue
    t = t.replace('’', "'").replace('‘', "'").replace('“', '"').replace('”', '"')
    t = t.replace('–', '-').replace('—', ' - ').replace('\xa0', ' ')
    lines.append({'h': '= ', 'room': '== ', 'q': '> ', 'li': '- ', 'p': ''}[kind] + t)
with open(os.path.join(out, 'guide.txt'), 'w', encoding='cp1252', errors='replace', newline='\r\n') as f:
    f.write('\n\n'.join(lines) + '\n')
title = re.search(r'<title>(.*?)</title>', src, re.S)
canon = re.search(r'<link rel="canonical" href="([^"]+)"', src)
with open(os.path.join(out, 'pack.ini'), 'w', encoding='cp1252', errors='replace', newline='\r\n') as f:
    f.write('[credits]\n; made from a page saved on this computer: for its own use only, not to be shared\n')
    f.write('source = %s\n' % (canon.group(1) if canon else (title.group(1).strip() if title else page)))
chapters = [t for k, t in g.blocks if k == 'h' and g.on]
print('guide: %d blocks, %d chapters, %d pictures -> %s' % (len(lines), sum(1 for l in lines if l.startswith('= ')), n, out))
for l in lines:
    if l.startswith('= '):
        print('  chapter:', l[2:])
