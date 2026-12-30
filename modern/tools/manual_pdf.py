#!/usr/bin/env python3
"""Makes the user manual's PDF: manual_pdf.py docs/manual/manual.html OUT.pdf

What manual.html doesn't have to say for itself is put in on the way:
- Links (owner 2026-12-30): the contents, with page numbers for a printed copy; every "chapter 12" in the text; "In
  this chapter" under each chapter's heading; "Contents" under each heading, to go back; and the PDF's side panel, the
  chapters with their sections under them (LibreOffice leaves the chapters out of its own).
- The page's number and the edition at the foot of every page but the cover (owner 2026-12-30), the numbers the
  contents gives.
- The pictures, inside the page: LibreOffice (an update between 2026-11-25 and 2026-12-29) leaves linked ones out of a
  headless conversion without saying so.
Two passes: the first finds the page each chapter is on. It stops on a missing picture, a link to nowhere, a chapter
missing from the contents, or a PDF without its pictures, links or bookmarks.
Needs LibreOffice Writer, poppler-utils, python3-pypdf and python3-reportlab."""
import base64
import html
import io
import mimetypes
import pathlib
import re
import subprocess
import sys
import tempfile

from pypdf import PdfReader, PdfWriter
from pypdf.generic import Fit
from reportlab.pdfgen import canvas

src, out = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
page = src.read_text(encoding="utf-8")


def plain(s):
    return " ".join(html.unescape(re.sub(r"<[^>]+>", "", s)).split())


# --- headings: a name each, a way back, and what's in the chapter
parts = re.split(r"(<h1\b[^>]*>.*?</h1>)", page, flags=re.S)
chapters = {}
panel = []   # (name, title, its sections) for the side panel
for i in range(1, len(parts), 2):
    title = re.search(r">(.*?)</h1>", parts[i], re.S)[1]
    number = re.match(r"(\d+)\. ", plain(title))
    name = f"ch{number[1]}" if number else "contents" if plain(title) == "Contents" else f"part{i // 2}"
    if number:
        chapters[int(number[1])] = title
    parts[i] = parts[i].replace(title, f'<a name="{name}"></a>{title}', 1)
    sections = []
    if number or name in ("contents",) or plain(title).startswith("What's new"):
        panel.append((name, plain(title), sections))
    if not number:
        continue

    def section(m):
        sections.append((f"{name}-{len(sections) + 1}", m[2]))
        return f'{m[1]}<a name="{sections[-1][0]}"></a>{m[2]}</h2>'

    body = re.sub(r"(<h2\b[^>]*>)(.*?)</h2>", section, parts[i + 1], flags=re.S)
    nav = '<p style="font-size:8pt"><a href="#contents">&#8249; Contents</a>'
    if len(sections) > 1:
        nav += "<br><b>In this chapter:</b> " + " &middot; ".join(f'<a href="#{n}">{plain_t}</a>' for n, plain_t in
                                                                  ((n, html.escape(plain(t), quote=False)) for n, t in sections))
    parts[i + 1] = "\n" + nav + "</p>" + body
page = "".join(parts)

# --- "chapter 12", "chapters 7, 11 and 12" in the text: links (not in headings, commands or other links)
MENTION = re.compile(r"\b[Cc]hapters?\s+\d+(?:(?:,\s*|\s+and\s+|,\s+and\s+)\d+(?!\s*[\"%$]))*")


def mention(m):
    def link(n):
        return f'<a href="#ch{n[0]}">{n[0]}</a>' if int(n[0]) in chapters else n[0]
    one = re.fullmatch(r"([Cc]hapter\s+)(\d+)", m[0])
    if one and int(one[2]) in chapters:
        return f'<a href="#ch{one[2]}">{m[0]}</a>'
    return re.sub(r"\d+", link, m[0])


out_parts, skip = [], []
for piece in re.split(r"(<!--.*?-->|<[^>]+>)", page, flags=re.S):
    tag = re.match(r"<(/?)(\w+)", piece)
    if tag:
        if tag[2].lower() in ("a", "h1", "h2", "h3", "pre", "code", "title", "style"):
            if tag[1]:
                skip and skip.pop()
            else:
                skip.append(tag[2])
    elif not skip and not piece.startswith("<!--"):
        piece = MENTION.sub(mention, piece)
    out_parts.append(piece)
page = "".join(out_parts)

# --- pictures
missing, pictures = [], 0


def embed(m):
    global pictures
    f = src.parent / m[2]
    if not f.is_file():
        missing.append(m[2])
        return m[0]
    pictures += 1
    return f"{m[1]}data:{mimetypes.guess_type(f.name)[0] or 'image/png'};base64,{base64.b64encode(f.read_bytes()).decode()}{m[3]}"


page = re.sub(r'(<img\b[^>]*?\bsrc=")([^"]+)(")', embed, page)
if missing:
    sys.exit("Missing pictures:\n" + "\n".join(sorted(set(missing))))

# --- nothing points nowhere; the contents has every chapter, in order
names = set(re.findall(r'\b(?:name|id)="([^"]+)"', page))
lost = sorted({h for h in re.findall(r'href="#([^"]+)"', page) if h not in names})
if lost:
    sys.exit("Links to nowhere: " + ", ".join(lost))
toc = re.search(r'(name="contents".*?)<ol>(.*?)</ol>', page, re.S)
entries = re.findall(r"<li>(.*?)</li>", toc[2], re.S)
if len(entries) != len(chapters) or sorted(chapters) != list(range(1, len(entries) + 1)):
    sys.exit(f"The contents lists {len(entries)} chapters; the manual has {len(chapters)}.")


def contents(pages):
    rows = "".join(f'<tr><td width="7%" align="right">{n}.</td><td width="83%"><a href="#ch{n}">{t}</a></td>'
                   f'<td width="10%" align="right"><a href="#ch{n}">{pages.get(n, 100)}</a></td></tr>\n' for n, t in enumerate(entries, 1))
    return page[:toc.start()] + toc[1] + f'<table border="0" cellpadding="1" cellspacing="0" width="100%">\n{rows}</table>' + page[toc.end():]


OPTIONS = '{"ExportBookmarksToPDFDestination":{"type":"boolean","value":"true"}}'

LETTER = """<?xml version="1.0" encoding="UTF-8"?>
<oor:items xmlns:oor="http://openoffice.org/2001/registry" xmlns:xs="http://www.w3.org/2001/XMLSchema" xmlns:xsi="http://www.w3.org/2001/XMLSchema-instance">
<item oor:path="/org.openoffice.Setup/L10N"><prop oor:name="ooSetupSystemLocale" oor:op="fuse"><value>en-US</value></prop></item>
</oor:items>
"""


def convert(text, folder):
    f = pathlib.Path(folder) / "manual.html"
    f.write_text(text, encoding="utf-8")
    # US Letter: newer LibreOffice goes by the page's @page size (inches; it doesn't know the word letter), older by
    # its locale setting, A4 without one.
    office = pathlib.Path(folder, "office")
    (office / "user").mkdir(parents=True, exist_ok=True)
    (office / "user" / "registrymodifications.xcu").write_text(LETTER, encoding="utf-8")
    subprocess.run(["soffice", f"-env:UserInstallation={office.as_uri()}", "--headless", "--convert-to", "pdf:writer_web_pdf_Export:" + OPTIONS, "--outdir", folder, str(f)],
                   check=True, stdout=subprocess.DEVNULL)
    return f.with_suffix(".pdf")


# Where each name is: {"ch12": (page from 0, left, top)}.
def places(reader):
    return {n.lstrip("/"): (reader.get_destination_page_number(d), d.left, d.top) for n, d in reader.named_destinations.items()}


def pages_of(where):
    return {n: where[f"ch{n}"][0] + 1 for n in chapters if f"ch{n}" in where}


with tempfile.TemporaryDirectory() as folder:
    pages = pages_of(places(PdfReader(convert(contents({}), folder))))
    made = convert(contents(pages), folder)
    where = places(PdfReader(made))
    if pages_of(where) != pages or len(pages) != len(chapters):
        sys.exit(f"The page numbers didn't settle: {len(pages)} of {len(chapters)} chapters found.")

    book = PdfWriter(clone_from=str(made))
    book.root_object.pop("/Outlines", None)
    title = plain(re.search(r"<title>(.*?)</title>", page, re.S)[1])
    book.add_metadata({"/Title": title})
    foot = io.BytesIO()
    pen = canvas.Canvas(foot)
    for n, p in enumerate(book.pages, 1):
        width = float(p.mediabox.width)
        pen.setPageSize((width, float(p.mediabox.height)))
        if n > 1:
            pen.setFillGray(0.35)
            pen.setFont("Helvetica", 8)
            pen.drawString(57, 21, title)
            pen.setFont("Helvetica-Bold", 10)
            pen.drawRightString(width - 57, 21, str(n))
        pen.showPage()
    pen.save()
    feet = PdfReader(foot)
    for p, f in zip(book.pages, feet.pages):
        p.merge_page(f)
    for name, heading, sections in panel:
        at = where[name]
        top = book.add_outline_item(heading, at[0], fit=Fit.xyz(float(at[1]), float(at[2]), 0), is_open=False)
        for n, t in sections:
            book.add_outline_item(plain(t), where[n][0], parent=top, fit=Fit.xyz(float(where[n][1]), float(where[n][2]), 0))
    book.page_mode = "/UseOutlines"   # the side panel is open when the PDF is
    book.write(str(out))

reader = PdfReader(out)
links = sum(1 for p in reader.pages for a in p.get("/Annots") or [] if a.get_object().get("/Subtype") == "/Link")
numbered = all(re.search(rf"(?m)^\s*{n}\s*$|{re.escape(title)}\s*{n}\b", p.extract_text()) for n, p in enumerate(reader.pages, 1) if n > 1)
if any((round(p.mediabox.width), round(p.mediabox.height)) != (612, 792) for p in reader.pages):
    sys.exit("The pages aren't US Letter.")
if not numbered:
    sys.exit("A page has lost its number.")
inside = subprocess.run(["pdfimages", "-list", str(out)], capture_output=True, text=True, check=True).stdout.count("\n") - 2
listed = sum(1 for x in reader.outline if not isinstance(x, list))
if inside < pictures or links < 10 * len(chapters) or listed != len(panel):
    sys.exit(f"The PDF has lost something: {inside} pictures (of {pictures}), {links} links, {listed} in the side panel.")
print(f"{out.name}: {len(reader.pages)} pages, {inside} pictures, {links} links, {listed} in the side panel, {out.stat().st_size:,} bytes")
