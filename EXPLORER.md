# EXPLORER — brief for a research sub-agent

A scratch brief, not documentation of existing code. AGENTS.md is the briefing for
the kernel; this is a self-contained prompt for researching a browser engine for
Mysti.

Context you need: **StrangeOS** is a hobby 64-bit UEFI-standalone OS at
`/home/nik/strangeos`. It owns the machine from `ExitBootServices` onward. It has
its own heap, its own framebuffer blitter, its own font (an 8×8 bitmap), its own
scheduler, and its own network stack (DNS + TCP + BearSSL TLS, all working). There
is **no libc** — only a tiny `kernel/lib/libc/` with a handful of headers. Every
dependency must be freestanding: no POSIX, no `mmap`, no threads, no filesystem,
no sockets. Ring 3 exists and `.self` programs run at CPL 3, but there is no
multi-process model yet and `net.c` is single-connection by design.

Constraints that matter more than they look:

- **C or Rust, compiled with `clang --target=x86_64-unknown-none
  -ffreestanding -fno-builtin -mno-red-zone -mno-sse -mno-sse2 -fno-pic -fno-pie`.**
  Anything needing `malloc`, `memcpy` from a libc, or POSIX headers has to be
  vendored and adapted, not just included.
- No dynamic linking. Static archive or amalgamated single-file sources only.
- Must not require a real filesystem (FAT32 via our own driver only) or threads.
- Licence must be permissive (MIT/BSD/Apache/public-domain). **Not LGPL/GPL** —
  this is a hobby project and copyleft would be awkward to vendor.

## Deliverable

A written report, saved to `~/agents/strangeos/BROWSER_RESEARCH.md`, with these
sections. Cite a URL and a licence for every library you recommend, and say
explicitly when you could not verify something.

### 1. Embeddable HTML engines

Which HTML5 parser can actually be built here? Compare at minimum:

- **lexbor** (C) — spec-compliant, but large and has its own memory model
- **gumbo-parser** (C, Google) — solid, bindings-heavy
- **lol_html** (C API, Rust core) — streaming, but pulls Rust in
- **Moduus / Servo css** pieces
- **nanohtml**, **html5ever**, or anything genuinely tiny

For each: C or Rust, rough line count, licence, does it call `malloc`/write to
disk/open sockets, and what it would take to make it freestanding. **Say plainly
if the honest answer is "none of them fit and we should write our own".**

### 2. CSS

- **libcss** (from Servo) — the obvious C option; how big, how much of CSS does it
  actually cover (selectors? cascade? inheritance?)
- **tinycss2**, **cssparser** (Rust)
- Realistically: is a *subset* parser better here — selectors + a few properties
  we care about? Give a concrete list of what a first version should support.

### 3. Rendering

- **stb_truetype** and **stb_image** — public domain, single header. Are these
  usable as-is? What does the text rasteriser need that we do not have (it wants
  a real `malloc`, and produces anti-aliased bitmaps — do we want AA or a
  1-bit path matching our existing 8×8 font?)
- **microui** — single-header immediate-mode UI. Would its drawing model fit our
  `gfx_fill_rect`/`gfx_draw_char` layer, or does it need its own renderer?
- **blend2d**, **plutovg/cairo** — probably too heavy; confirm or deny.
- Font *parsing* we would need for real web text (TTF/OTF/WOFF). Is a TrueType
  glyph rasteriser a reasonable weekend project or a month?

### 4. JavaScript (optional)

- **QuickJS** and **duktape** — sizes, licences, whether either can build
  freestanding without a libc. If we cannot get JS running, say so and specify
  what a browser with *no* JS should do instead (e.g. refuse to render scripts,
  or strip them).

### 5. Compression (needed regardless)

- **miniz** or **tinfl** — single-file DEFLATE. Required for DOCX (ZIP) and for
  any PDF using `FlateDecode`. Confirm licence and freestanding-ability.

### 6. Worked examples of writing these parsers

Find and summarise **tutorials, blog posts, book chapters or small projects that
actually implement an HTML tokenizer, a CSS box-layout engine, or a tiny browser
end to end**. We want the ones that show the *structure* of the thing, not
libraries to adopt. Specifically hunt for:

- hand-written HTML tokenisers (tag/attribute/text state machines)
- from-scratch CSS box layout (the block/inline formatting context algorithm)
- "build a browser in N lines / N days" projects and what they skip
- any write-up of *why* HTML parsing is harder than it looks (implied end tags,
  misnested formatting elements, the tree-construction stage)

Prefer sources that show working code over prose. For each: title, URL, what it
teaches, and how much of it applies to a from-scratch engine.

### 7. A recommendation

End with a concrete, ordered recommendation:

1. Which third-party pieces to vendor, and which to write ourselves.
2. A realistic phasing for Mysti — first milestone that shows something on
   screen, then what each subsequent milestone adds.
3. The two or three biggest risks, stated as risks rather than as optimism.

Be honest about scale. A text-mode HTML viewer that renders headings,
paragraphs, bold/italic and links is a completely different proposition from a
CSS-capable browser, and the difference should be visible in the phasing.

## What not to do

- Do not modify anything under `/home/nik/strangeos`. This is research only.
- Do not read or touch `BearSSL/` or `kernel/net/tls/bearssl/`.
- Do not start writing a browser. Deliver the report and stop.
- Do not recommend anything that needs a real OS underneath without saying so
  plainly and describing the porting cost.