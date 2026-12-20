#!/usr/bin/env python3
"""Collect, normalize, index, and search vendor documentation.

The tool is intentionally usable with the bundled Codex Python runtime, but
keeps HTML parsing mostly dependency-light so it can also run from the MSYS2
Python installation.  PDF extraction uses pypdf (with pdfplumber table support
when available).

Typical workflow:

    python agent/doc_tool.py fetch --set nvjpeg2k
    python agent/doc_tool.py index --input docs/vendor/nvidia_nvjpeg2k_v0.12
    python agent/doc_tool.py search --input docs/vendor/nvidia_nvjpeg2k_v0.12 \
        --query "nvjpeg2kDecodeParamsSetDecodeArea"
    python agent/doc_tool.py convert-pdf --input vendor.pdf --output vendor.md
"""

from __future__ import annotations

import argparse
import hashlib
import html as html_lib
import json
import re
import sys
import textwrap
import urllib.error
import urllib.request
from html.parser import HTMLParser
from pathlib import Path
from typing import Any, Iterable
from urllib.parse import urldefrag, urljoin, urlparse


VERSION = "0.1.0"
PROJECT_ROOT = Path(__file__).resolve().parents[1]
DEFAULT_DOC_ROOT = PROJECT_ROOT / "docs" / "vendor" / "nvidia_nvjpeg2k_v0.12"
GENERATED_NAMES = {"index.json", "chunks.jsonl", "manifest.json"}
SKIP_DIRECTORIES = {".git", "__pycache__", "source"}

DOC_SETS: dict[str, dict[str, Any]] = {
    "nvjpeg2k": {
        "title": "NVIDIA nvJPEG2000 0.12",
        "version": "0.12.0",
        "root_url": "https://docs.nvidia.com/cuda/nvjpeg2000/",
        "pages": [
            ("index", "https://docs.nvidia.com/cuda/nvjpeg2000/"),
            ("releasenotes", "https://docs.nvidia.com/cuda/nvjpeg2000/releasenotes.html"),
            ("installation", "https://docs.nvidia.com/cuda/nvjpeg2000/installation.html"),
            ("quickstartguide", "https://docs.nvidia.com/cuda/nvjpeg2000/quickstartguide.html"),
            ("apireference", "https://docs.nvidia.com/cuda/nvjpeg2000/apireference.html"),
            ("license", "https://docs.nvidia.com/cuda/nvjpeg2000/license.html"),
            ("acknowledgements", "https://docs.nvidia.com/cuda/nvjpeg2000/acknowledgements.html"),
        ],
        "samples": "https://github.com/NVIDIA/CUDALibrarySamples/tree/main/nvJPEG2000",
    },
    # NVIDIA still serves these two 0.8.1 pages from the current documentation
    # directory, but the 0.12 landing page no longer links to them.  Keep them
    # in a separate set so historical API details cannot be mistaken for the
    # current ABI.
    "nvjpeg2k_hidden_081": {
        "title": "NVIDIA nvJPEG2000 hidden reference pages (0.8.1)",
        "version": "0.8.1",
        "root_url": "https://docs.nvidia.com/cuda/nvjpeg2000/",
        "pages": [
            ("introduction", "https://docs.nvidia.com/cuda/nvjpeg2000/introduction.html"),
            ("userguide", "https://docs.nvidia.com/cuda/nvjpeg2000/userguide.html"),
        ],
        "samples": "https://github.com/NVIDIA/CUDALibrarySamples/tree/master/nvJPEG2000",
    },
    "nvjpeg2k_archive_020": {
        "title": "NVIDIA nvJPEG2000 CUDA 11.2.2 archive (0.2.0)",
        "version": "0.2.0",
        "root_url": "https://docs.nvidia.com/cuda/archive/11.2.2/nvjpeg2000/",
        "pages": [
            ("index", "https://docs.nvidia.com/cuda/archive/11.2.2/nvjpeg2000/index.html"),
            ("releasenotes", "https://docs.nvidia.com/cuda/archive/11.2.2/nvjpeg2000/releasenotes.html"),
            ("userguide", "https://docs.nvidia.com/cuda/archive/11.2.2/nvjpeg2000/userguide.html"),
            ("license", "https://docs.nvidia.com/cuda/archive/11.2.2/nvjpeg2000/license.html"),
            ("acknowledgements", "https://docs.nvidia.com/cuda/archive/11.2.2/nvjpeg2000/acknowledgements.html"),
        ],
        "samples": "https://github.com/NVIDIA/CUDALibrarySamples/tree/master/nvJPEG2000",
    },
}


class DocToolError(RuntimeError):
    """An expected, user-actionable documentation tool error."""


def resolve_path(value: str | None, default: Path | None = None) -> Path:
    if not value:
        if default is None:
            raise DocToolError("A path is required.")
        return default
    path = Path(value)
    if not path.is_absolute():
        path = PROJECT_ROOT / path
    return path.resolve()


def write_text(path: Path, value: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(value, encoding="utf-8", newline="\n")


def write_json(path: Path, value: Any) -> None:
    write_text(path, json.dumps(value, ensure_ascii=False, indent=2) + "\n")


def sha256_bytes(value: bytes) -> str:
    return hashlib.sha256(value).hexdigest()


def normalize_inline(value: str) -> str:
    value = html_lib.unescape(value).replace("\xa0", " ")
    value = re.sub(r"[ \t\r\f\v]+", " ", value)
    value = re.sub(r" *\n *", "\n", value)
    return value.strip()


def normalize_markdown(value: str) -> str:
    value = value.replace("\r\n", "\n").replace("\r", "\n").replace("\xa0", " ")
    result: list[str] = []
    in_fence = False
    for raw_line in value.split("\n"):
        line = raw_line.rstrip()
        if line.strip().startswith("```"):
            in_fence = not in_fence
        elif not in_fence:
            line = re.sub(r"[ \t]+", " ", line)
        result.append(line)

    compact: list[str] = []
    blank_count = 0
    for line in result:
        if line.strip():
            blank_count = 0
            compact.append(line)
        else:
            blank_count += 1
            if blank_count <= 2:
                compact.append("")
    return "\n".join(compact).strip() + "\n"


def _tag_name(element: Any) -> str:
    tag = getattr(element, "tag", "")
    return tag.lower() if isinstance(tag, str) else ""


def _href_to_markdown(text: str, href: str, base_url: str) -> str:
    text = normalize_inline(text)
    if not text:
        return ""
    # NVIDIA's generated headings contain an empty anchor link rendered as
    # `[#](#heading)`.  Keeping that navigation marker makes headings noisy
    # and hurts search ranking, so discard it while preserving real links.
    if text in {"#", "¶", "🔗"}:
        return ""
    if not href:
        return text
    if href.startswith("#"):
        return f"[{text}]({href})"
    if href.startswith("http://") or href.startswith("https://"):
        return f"[{text}]({href})"
    if base_url and href.startswith("/"):
        return f"[{text}]({urljoin(base_url, href)})"
    return text


def _inline_text(element: Any, base_url: str = "") -> str:
    parts: list[str] = []
    if getattr(element, "text", None):
        parts.append(str(element.text))
    for child in element:
        tag = _tag_name(child)
        if tag == "br":
            parts.append("\n")
        elif tag == "code":
            code = normalize_inline("".join(child.itertext()))
            parts.append(f"`{code}`" if code else "")
        elif tag == "a":
            child_text = _inline_text(child, base_url)
            parts.append(_href_to_markdown(child_text, str(child.get("href", "")), base_url))
        else:
            parts.append(_inline_text(child, base_url))
        if getattr(child, "tail", None):
            parts.append(str(child.tail))
    return normalize_inline("".join(parts))


def _render_table(element: Any, base_url: str) -> str:
    rows: list[list[str]] = []
    for row in element.xpath(".//tr"):
        cells = row.xpath("./th|./td")
        values = [_inline_text(cell, base_url).replace("|", "\\|") for cell in cells]
        if values:
            rows.append(values)
    if not rows:
        return ""
    width = max(len(row) for row in rows)
    rows = [row + [""] * (width - len(row)) for row in rows]
    lines = ["| " + " | ".join(rows[0]) + " |", "| " + " | ".join("---" for _ in range(width)) + " |"]
    lines.extend("| " + " | ".join(row) + " |" for row in rows[1:])
    return "\n".join(lines)


def _render_list(element: Any, base_url: str, ordered: bool) -> str:
    lines: list[str] = []
    items = element.xpath("./li")
    for number, item in enumerate(items, start=1):
        prefix = f"{number}. " if ordered else "- "
        nested = item.xpath("./ul|./ol")
        item_parts: list[str] = []
        if item.text:
            item_parts.append(str(item.text))
        for child in item:
            if _tag_name(child) not in ("ul", "ol"):
                item_parts.append(_inline_text(child, base_url))
            if child.tail:
                item_parts.append(str(child.tail))
        item_text = normalize_inline("".join(item_parts))
        if item_text:
            lines.append(prefix + item_text)
        for child in nested:
            nested_text = _render_list(child, base_url, _tag_name(child) == "ol")
            if nested_text:
                lines.extend("  " + line for line in nested_text.splitlines())
    return "\n".join(lines)


_BLOCK_TAGS = {
    "address",
    "article",
    "blockquote",
    "dd",
    "div",
    "dl",
    "dt",
    "h1",
    "h2",
    "h3",
    "h4",
    "h5",
    "h6",
    "li",
    "ol",
    "p",
    "pre",
    "section",
    "table",
    "ul",
}


def _render_block(element: Any, base_url: str) -> str:
    tag = _tag_name(element)
    if tag in {f"h{i}" for i in range(1, 7)}:
        heading = _inline_text(element, base_url)
        return f"{'#' * int(tag[1])} {heading}" if heading else ""
    if tag in {"p", "dt", "dd", "figcaption"}:
        return _inline_text(element, base_url)
    if tag == "pre":
        code = "".join(element.itertext()).strip("\n")
        return f"```text\n{code}\n```" if code else ""
    if tag == "table":
        return _render_table(element, base_url)
    if tag in {"ul", "ol"}:
        return _render_list(element, base_url, tag == "ol")
    if tag == "blockquote":
        quote = _inline_text(element, base_url)
        return "\n".join("> " + line for line in quote.splitlines()) if quote else ""

    children = list(element)
    has_block_child = any(_tag_name(child) in _BLOCK_TAGS for child in children)
    if not has_block_child:
        return _inline_text(element, base_url)

    parts: list[str] = []
    if getattr(element, "text", None) and str(element.text).strip():
        parts.append(normalize_inline(str(element.text)))
    for child in children:
        rendered = _render_block(child, base_url)
        if rendered:
            parts.append(rendered)
        if getattr(child, "tail", None) and str(child.tail).strip():
            parts.append(normalize_inline(str(child.tail)))
    return "\n\n".join(parts)


class _BasicHTMLParser(HTMLParser):
    """Small fallback parser for environments without lxml."""

    def __init__(self) -> None:
        super().__init__(convert_charrefs=True)
        self.blocks: list[str] = []
        self.buffer: list[str] = []
        self.stack: list[str] = []
        self.list_depth = 0
        self.list_number: list[int] = []

    def _flush(self) -> None:
        value = normalize_inline("".join(self.buffer))
        self.buffer = []
        if value:
            self.blocks.append(value)

    def handle_starttag(self, tag: str, attrs: list[tuple[str, str | None]]) -> None:
        tag = tag.lower()
        if tag in {"script", "style", "nav", "footer", "header", "aside"}:
            self.stack.append(tag)
            return
        if self.stack and self.stack[-1] in {"script", "style", "nav", "footer", "header", "aside"}:
            self.stack.append(tag)
            return
        if tag in {"h1", "h2", "h3", "h4", "h5", "h6", "p", "div", "section", "pre"}:
            self._flush()
            self.stack.append(tag)
            if tag == "h1":
                self.buffer.append("# ")
            elif tag == "h2":
                self.buffer.append("## ")
            elif tag == "h3":
                self.buffer.append("### ")
            elif tag == "h4":
                self.buffer.append("#### ")
            elif tag == "h5":
                self.buffer.append("##### ")
            elif tag == "h6":
                self.buffer.append("###### ")
        elif tag == "br":
            self.buffer.append("\n")
        elif tag == "li":
            self._flush()
            prefix = "- " if not self.list_number else f"{self.list_number[-1]}. "
            self.buffer.append("  " * max(self.list_depth - 1, 0) + prefix)
            self.stack.append(tag)
        elif tag == "ul":
            self._flush()
            self.list_depth += 1
            self.stack.append(tag)
        elif tag == "ol":
            self._flush()
            self.list_depth += 1
            self.list_number.append(1)
            self.stack.append(tag)
        else:
            self.stack.append(tag)

    def handle_endtag(self, tag: str) -> None:
        tag = tag.lower()
        if tag in {"h1", "h2", "h3", "h4", "h5", "h6", "p", "div", "section", "pre", "li"}:
            self._flush()
        if tag == "ul":
            self.list_depth = max(0, self.list_depth - 1)
        elif tag == "ol":
            self.list_depth = max(0, self.list_depth - 1)
            if self.list_number:
                self.list_number.pop()
        if self.stack:
            try:
                index = len(self.stack) - 1 - self.stack[::-1].index(tag)
                del self.stack[index:]
            except ValueError:
                pass

    def handle_data(self, data: str) -> None:
        if self.stack and any(tag in {"script", "style", "nav", "footer", "header", "aside"} for tag in self.stack):
            return
        self.buffer.append(data)


def html_to_markdown(data: bytes, source_url: str = "") -> tuple[str, str]:
    """Return a title and a compact Markdown representation of an HTML page."""
    try:
        from lxml import html as lxml_html  # type: ignore

        root = lxml_html.fromstring(data)
        title = normalize_inline(root.xpath("string(//title)"))
        candidates = root.xpath("//main | //*[@id='main-content'] | //article | //*[@role='main']")
        content = max(candidates, key=lambda node: len(" ".join(node.itertext()))) if candidates else root
        for bad in content.xpath(
            ".//script | .//style | .//nav | .//footer | .//header | .//aside | .//form | .//button "
            "| .//a[@id='openPopupButton'] | .//a[contains(@href, 'surveys.hotjar.com')]"
        ):
            parent = bad.getparent()
            if parent is not None:
                parent.remove(bad)
        body = _render_block(content, source_url)
    except Exception:
        parser = _BasicHTMLParser()
        parser.feed(data.decode("utf-8", errors="replace"))
        parser.close()
        title_match = re.search(r"(?is)<title[^>]*>(.*?)</title>", data.decode("utf-8", errors="replace"))
        title = normalize_inline(title_match.group(1)) if title_match else ""
        body = "\n\n".join(parser.blocks)

    title = title or "Untitled document"
    return title, normalize_markdown(body)


def make_markdown_document(title: str, body: str, source: str = "") -> str:
    header = []
    if source:
        header.append(f"<!-- source: {source} -->")
    header.append(f"# {title}")
    header.append("")
    return normalize_markdown("\n".join(header) + body)


def _load_pdf_pages(path: Path, include_tables: bool = False) -> list[dict[str, Any]]:
    try:
        from pypdf import PdfReader  # type: ignore
    except ImportError as exc:
        raise DocToolError(
            "PDF extraction requires pypdf. Use agent/docs.ps1 so the bundled "
            "workspace Python is selected, or install pypdf in the chosen Python."
        ) from exc

    reader = PdfReader(str(path))
    table_pages: dict[int, list[list[list[str]]]] = {}
    if include_tables:
        try:
            import pdfplumber  # type: ignore

            with pdfplumber.open(str(path)) as pdf:
                for number, page in enumerate(pdf.pages, start=1):
                    tables = page.extract_tables() or []
                    if tables:
                        table_pages[number] = tables
        except ImportError:
            pass

    pages: list[dict[str, Any]] = []
    for number, page in enumerate(reader.pages, start=1):
        try:
            text = page.extract_text(extraction_mode="layout") or ""
        except TypeError:
            text = page.extract_text() or ""
        text = normalize_markdown(text)
        tables = table_pages.get(number, [])
        pages.append({"page": number, "text": text.rstrip(), "tables": tables})
    return pages


def pdf_pages_to_markdown(path: Path, pages: list[dict[str, Any]]) -> str:
    lines = [f"<!-- source: {path.resolve()} -->", f"# {path.stem}", ""]
    for page in pages:
        number = int(page["page"])
        lines.extend([f"<!-- page: {number} -->", f"## Page {number}", ""])
        if page["text"]:
            lines.extend([str(page["text"]), ""])
        for table in page.get("tables", []):
            rows = [[normalize_inline(str(cell or "")).replace("|", "\\|") for cell in row] for row in table]
            rows = [row for row in rows if any(row)]
            if not rows:
                continue
            width = max(len(row) for row in rows)
            rows = [row + [""] * (width - len(row)) for row in rows]
            lines.append("| " + " | ".join(rows[0]) + " |")
            lines.append("| " + " | ".join("---" for _ in range(width)) + " |")
            lines.extend("| " + " | ".join(row) + " |" for row in rows[1:])
            lines.append("")
    return normalize_markdown("\n".join(lines))


def pdf_pages_to_text(pages: list[dict[str, Any]]) -> str:
    lines: list[str] = []
    for page in pages:
        lines.extend([f"[Page {page['page']}]"])
        if page["text"]:
            lines.append(str(page["text"]))
        lines.append("")
    return "\n".join(lines).strip() + "\n"


def convert_pdf(input_path: Path, output_path: Path | None, output_format: str, include_tables: bool) -> Path:
    if not input_path.is_file():
        raise DocToolError(f"PDF file not found: {input_path}")
    pages = _load_pdf_pages(input_path, include_tables)
    if output_path is None:
        output_path = input_path.with_suffix({"markdown": ".md", "text": ".txt", "json": ".json"}[output_format])
    if output_path.exists() and output_path.is_dir():
        output_path = output_path / f"{input_path.stem}.{'md' if output_format == 'markdown' else output_format}"

    if output_format == "markdown":
        value = pdf_pages_to_markdown(input_path, pages)
    elif output_format == "text":
        value = pdf_pages_to_text(pages)
    else:
        value = json.dumps(
            {
                "kind": "pdf",
                "source": str(input_path.resolve()),
                "sha256": sha256_bytes(input_path.read_bytes()),
                "pages": pages,
            },
            ensure_ascii=False,
            indent=2,
        ) + "\n"
    write_text(output_path, value)
    print(f"Converted {input_path} -> {output_path} ({len(pages)} page(s), {output_format})")
    return output_path


def _download(url: str) -> bytes:
    request = urllib.request.Request(
        url,
        headers={"User-Agent": "mpv-ac4-doc-tool/0.1 (+local documentation indexer)"},
    )
    try:
        with urllib.request.urlopen(request, timeout=30) as response:
            return response.read()
    except urllib.error.URLError as exc:
        raise DocToolError(f"Could not download {url}: {exc}") from exc


def _canonical_internal_url(candidate: str, root_url: str) -> str | None:
    root = urlparse(root_url)
    parsed = urlparse(urldefrag(candidate)[0])
    if parsed.scheme not in {"http", "https"} or parsed.netloc != root.netloc:
        return None
    if not parsed.path.startswith(root.path):
        return None
    if parsed.path.startswith(root.path + "_static/"):
        return None
    if parsed.path == root.path + "index.html":
        parsed_path = root.path
    else:
        parsed_path = parsed.path
    if parsed_path.endswith("/"):
        return f"{parsed.scheme}://{parsed.netloc}{parsed_path}"
    if not parsed_path.lower().endswith((".html", ".htm")):
        return None
    if parsed_path.rsplit("/", 1)[-1].lower() == "search.html":
        return None
    return f"{parsed.scheme}://{parsed.netloc}{parsed_path}"


def _relative_html_path(url: str, root_url: str) -> Path:
    root = urlparse(root_url)
    parsed = urlparse(url)
    relative = parsed.path[len(root.path):].lstrip("/")
    if not relative or relative.endswith("/"):
        relative = relative + "index.html"
    path = Path(relative)
    if path.suffix.lower() not in {".html", ".htm"}:
        raise DocToolError(f"Internal documentation URL is not HTML: {url}")
    return path


def _discover_internal_pages(data: bytes, current_url: str, root_url: str) -> list[str]:
    text = data.decode("utf-8", errors="replace")
    discovered: set[str] = set()
    for href in re.findall(r"href\s*=\s*[\"']([^\"']+)[\"']", text, re.IGNORECASE):
        candidate = _canonical_internal_url(urljoin(current_url, html_lib.unescape(href)), root_url)
        if candidate:
            discovered.add(candidate)
    return sorted(discovered)


def _load_or_download_page(url: str, raw_path: Path, force: bool) -> bytes:
    if raw_path.exists() and not force:
        print(f"Keeping {raw_path}")
        return raw_path.read_bytes()
    print(f"Downloading {url}")
    data = _download(url)
    raw_path.parent.mkdir(parents=True, exist_ok=True)
    raw_path.write_bytes(data)
    return data


def fetch_docset(set_name: str, output_dir: Path, force: bool, crawl: bool, max_pages: int) -> None:
    if set_name not in DOC_SETS:
        raise DocToolError(f"Unknown documentation set {set_name!r}. Available: {', '.join(DOC_SETS)}")
    spec = DOC_SETS[set_name]
    source_dir = output_dir / "source"
    converted_dir = output_dir / "converted"
    source_dir.mkdir(parents=True, exist_ok=True)
    converted_dir.mkdir(parents=True, exist_ok=True)

    root_url = str(spec["root_url"])
    seed_pages = [(name, _canonical_internal_url(url, root_url) or url) for name, url in spec["pages"]]
    queue: list[tuple[str, str]] = list(seed_pages)
    queued = {url for _, url in queue}
    seen: set[str] = set()
    discovered_pages: list[dict[str, str]] = []

    while queue:
        if len(seen) >= max_pages:
            raise DocToolError(f"Documentation crawl exceeded -MaxPages {max_pages}; refusing to continue.")
        name, url = queue.pop(0)
        if url in seen:
            continue
        seen.add(url)
        relative_html = _relative_html_path(url, root_url)
        raw_path = source_dir / relative_html
        data = _load_or_download_page(url, raw_path, force)
        title, body = html_to_markdown(data, url)
        markdown_path = converted_dir / relative_html.with_suffix(".md")
        write_text(markdown_path, make_markdown_document(title, body, url))
        print(f"  -> {markdown_path.relative_to(output_dir)}")
        discovered_pages.append({"name": name, "url": url, "path": relative_html.as_posix()})

        if crawl:
            for internal_url in _discover_internal_pages(data, url, root_url):
                if internal_url not in seen and internal_url not in queued:
                    queued.add(internal_url)
                    discovered_name = _relative_html_path(internal_url, root_url).with_suffix("").as_posix()
                    queue.append((discovered_name, internal_url))

    manifest = {
        "tool_version": VERSION,
        "set": set_name,
        "title": spec["title"],
        "version": spec["version"],
        "root_url": root_url,
        "crawl": crawl,
        "max_pages": max_pages,
        "samples": spec.get("samples"),
        "pages": discovered_pages,
    }
    write_json(output_dir / "manifest.json", manifest)

    print(f"Documentation set ready: {output_dir} ({len(discovered_pages)} page(s))")
    build_index(output_dir, chunk_chars=6000)


def _source_comment(text: str) -> str:
    match = re.search(r"<!--\s*source:\s*(.*?)\s*-->", text, re.IGNORECASE)
    return match.group(1).strip() if match else ""


def _title_from_text(text: str, fallback: str) -> str:
    match = re.search(r"(?m)^#\s+(.+?)\s*$", text)
    return normalize_inline(match.group(1)) if match else fallback


def _headings_from_text(text: str) -> list[str]:
    return [normalize_inline(value) for value in re.findall(r"(?m)^#{1,6}\s+(.+?)\s*$", text)]


def _page_count(text: str) -> int:
    markers = re.findall(r"<!--\s*page:\s*(\d+)\s*-->", text, re.IGNORECASE)
    return max((int(value) for value in markers), default=0)


def _iter_source_files(root: Path) -> Iterable[Path]:
    allowed = {".md", ".txt", ".html", ".htm", ".pdf"}
    for path in sorted(root.rglob("*")):
        if not path.is_file() or path.suffix.lower() not in allowed:
            continue
        if any(part in SKIP_DIRECTORIES for part in path.relative_to(root).parts):
            continue
        if path.name in GENERATED_NAMES:
            continue
        yield path


def _pdf_converted_path(root: Path, pdf_path: Path) -> Path:
    relative = pdf_path.relative_to(root).with_suffix(".md")
    return root / "converted" / relative


def _read_document(path: Path, root: Path) -> tuple[str, str, str, Path]:
    suffix = path.suffix.lower()
    if suffix == ".pdf":
        converted = _pdf_converted_path(root, path)
        if converted.is_file():
            text = converted.read_text(encoding="utf-8", errors="replace")
            return text, _source_comment(text) or str(path.resolve()), "pdf", converted
        pages = _load_pdf_pages(path)
        text = pdf_pages_to_markdown(path, pages)
        write_text(converted, text)
        return text, str(path.resolve()), "pdf", converted
    if suffix in {".html", ".htm"}:
        data = path.read_bytes()
        title, body = html_to_markdown(data)
        text = make_markdown_document(title, body)
        return text, _source_comment(text), "html", path
    text = path.read_text(encoding="utf-8", errors="replace")
    return text, _source_comment(text), suffix.lstrip("."), path


def _chunk_markdown(text: str, doc_id: str, title: str, path: str, max_chars: int) -> list[dict[str, Any]]:
    blocks = re.split(r"\n\s*\n", text.replace("\r\n", "\n"))
    chunks: list[dict[str, Any]] = []
    current: list[str] = []
    current_page = 0
    current_heading = title

    def flush() -> None:
        nonlocal current
        value = re.sub(r"<!--.*?-->", "", "\n\n".join(current), flags=re.DOTALL).strip()
        if value:
            chunks.append(
                {
                    "id": f"{doc_id}#chunk-{len(chunks) + 1:04d}",
                    "document": doc_id,
                    "title": title,
                    "path": path,
                    "heading": current_heading,
                    "page": current_page or None,
                    "text": value,
                }
            )
        current = []

    for block in blocks:
        if not block.strip():
            continue
        marker = re.search(r"<!--\s*page:\s*(\d+)\s*-->", block, re.IGNORECASE)
        if marker:
            current_page = int(marker.group(1))
        heading = re.findall(r"(?m)^#{1,6}\s+(.+?)\s*$", block)
        if heading:
            new_heading = normalize_inline(heading[-1])
            if current and new_heading != current_heading:
                flush()
            current_heading = new_heading
        cleaned = block.strip()
        if re.fullmatch(r"<!--\s*(?:source|page):.*?-->", cleaned, re.IGNORECASE | re.DOTALL):
            continue
        if len(cleaned) > max_chars:
            if current:
                flush()
            for piece in textwrap.wrap(cleaned, width=max_chars, break_long_words=False, break_on_hyphens=False):
                current = [piece]
                flush()
            continue
        candidate = "\n\n".join(current + [cleaned])
        if current and len(candidate) > max_chars:
            flush()
        current.append(cleaned)
    flush()
    return chunks


def build_index(root: Path, chunk_chars: int) -> None:
    if not root.is_dir():
        raise DocToolError(f"Documentation directory not found: {root}")

    records: list[dict[str, Any]] = []
    all_chunks: list[dict[str, Any]] = []
    seen_converted: set[Path] = set()
    for path in _iter_source_files(root):
        if path.suffix.lower() == ".pdf":
            converted = _pdf_converted_path(root, path)
            if converted.is_file():
                continue
        text, source, kind, indexed_path = _read_document(path, root)
        if indexed_path in seen_converted:
            continue
        seen_converted.add(indexed_path)
        relative = indexed_path.relative_to(root).as_posix()
        doc_id = re.sub(r"[^A-Za-z0-9_.-]+", "::", relative.rsplit(".", 1)[0])
        title = _title_from_text(text, indexed_path.stem)
        record = {
            "id": doc_id,
            "title": title,
            "path": relative,
            "source": source,
            "kind": kind,
            "sha256": sha256_bytes(text.encode("utf-8")),
            "chars": len(text),
            "pages": _page_count(text),
            "headings": _headings_from_text(text),
        }
        records.append(record)
        all_chunks.extend(_chunk_markdown(text, doc_id, title, relative, chunk_chars))

    records.sort(key=lambda item: item["path"])
    all_chunks.sort(key=lambda item: item["id"])
    write_json(
        root / "index.json",
        {
            "tool_version": VERSION,
            "root": str(root),
            "documents": records,
            "document_count": len(records),
            "chunk_count": len(all_chunks),
        },
    )
    write_text(root / "chunks.jsonl", "".join(json.dumps(item, ensure_ascii=False) + "\n" for item in all_chunks))
    print(f"Indexed {len(records)} document(s) into {root}")
    print(f"Created {len(all_chunks)} searchable chunk(s)")


def _load_chunks(root: Path) -> list[dict[str, Any]]:
    path = root / "chunks.jsonl"
    if not path.is_file():
        raise DocToolError(f"Index not found: {path}. Run the Index task first.")
    chunks: list[dict[str, Any]] = []
    for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
        if line.strip():
            chunks.append(json.loads(line))
    return chunks


def _query_parts(query: str) -> tuple[list[str], list[str]]:
    phrases = [value.casefold() for value in re.findall(r'"([^"]+)"', query) if value.strip()]
    remainder = re.sub(r'"[^"]+"', " ", query)
    terms = [value.casefold() for value in re.findall(r"[\w.-]+", remainder, re.UNICODE) if value.strip()]
    return terms, phrases


def _snippet(text: str, terms: list[str], phrases: list[str], context: int) -> str:
    clean = re.sub(r"<!--.*?-->", "", text, flags=re.DOTALL)
    folded = clean.casefold()
    positions = [folded.find(term) for term in [*phrases, *terms] if folded.find(term) >= 0]
    position = min(positions) if positions else 0
    half = max(40, context // 2)
    start = max(0, position - half)
    end = min(len(clean), position + half)
    value = clean[start:end].strip()
    if start > 0:
        value = "..." + value
    if end < len(clean):
        value += "..."
    return re.sub(r"\s+", " ", value)


def search_chunks(root: Path, query: str, limit: int, context: int, document: str, output_json: bool) -> None:
    if not query.strip():
        raise DocToolError("Search query cannot be empty.")
    terms, phrases = _query_parts(query)
    if not terms and not phrases:
        raise DocToolError("Search query contains no searchable text.")
    results: list[dict[str, Any]] = []
    for chunk in _load_chunks(root):
        # The vendor workspace README contains command examples which may
        # mention the same API symbol as the real NVIDIA page.  Keep it
        # searchable explicitly with -Document README, but keep default API
        # lookups focused on the collected source material.
        if not document and str(chunk.get("path", "")).casefold() == "readme.md":
            continue
        if document and document.casefold() not in str(chunk.get("document", "")).casefold() and document.casefold() not in str(chunk.get("path", "")).casefold():
            continue
        haystack = str(chunk.get("text", "")).casefold()
        if any(term not in haystack for term in terms):
            continue
        if any(phrase not in haystack for phrase in phrases):
            continue
        score = sum(min(haystack.count(term), 8) for term in terms)
        score += sum(10 * haystack.count(phrase) for phrase in phrases)
        heading = str(chunk.get("heading", "")).casefold()
        score += sum(4 for term in terms if term in heading)
        score += sum(8 for phrase in phrases if phrase in heading)
        result = dict(chunk)
        result["score"] = score
        result["snippet"] = _snippet(str(chunk.get("text", "")), terms, phrases, context)
        results.append(result)

    results.sort(key=lambda item: (-int(item["score"]), str(item["path"]), str(item["id"])))
    results = results[: max(1, limit)]
    if output_json:
        print(json.dumps(results, ensure_ascii=False, indent=2))
        return
    if not results:
        print(f"No matches for: {query}")
        return
    for index, result in enumerate(results, start=1):
        page = f", page {result['page']}" if result.get("page") else ""
        print(f"[{index}] score={result['score']}  {result['path']}{page}")
        print(f"    {result['heading']}")
        print(f"    {result['snippet']}\n")


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(description="Fast local documentation fetcher, PDF converter, indexer, and search tool.")
    parser.add_argument("--version", action="version", version=VERSION)
    commands = parser.add_subparsers(dest="command", required=True)

    fetch = commands.add_parser("fetch", help="Download and normalize a supported vendor documentation set.")
    fetch.add_argument("--set", dest="set_name", default="nvjpeg2k", choices=sorted(DOC_SETS))
    fetch.add_argument("--output", type=Path, default=DEFAULT_DOC_ROOT)
    fetch.add_argument("--force", action="store_true", help="Redownload existing source pages.")
    fetch.add_argument("--crawl", action="store_true", help="Discover additional internal HTML pages under the documentation root.")
    fetch.add_argument("--max-pages", type=int, default=40, help="Safety limit for --crawl (default: 40).")

    convert = commands.add_parser("convert-pdf", help="Extract PDF text into Markdown, text, or JSON.")
    convert.add_argument("--input", required=True, type=Path)
    convert.add_argument("--output", type=Path)
    convert.add_argument("--format", choices=("markdown", "text", "json"), default="markdown")
    convert.add_argument("--tables", action="store_true", help="Extract tables with pdfplumber when available.")

    index = commands.add_parser("index", help="Build index.json and chunks.jsonl for a documentation directory.")
    index.add_argument("--input", type=Path, default=DEFAULT_DOC_ROOT)
    index.add_argument("--chunk-chars", type=int, default=6000)

    search = commands.add_parser("search", help="Search indexed chunks and print compact context.")
    search.add_argument("--input", type=Path, default=DEFAULT_DOC_ROOT)
    search.add_argument("--query", required=True)
    search.add_argument("--document", default="", help="Restrict matches to a document id or path fragment.")
    search.add_argument("--limit", type=int, default=8)
    search.add_argument("--context", type=int, default=360)
    search.add_argument("--json", dest="output_json", action="store_true")
    return parser


def main(argv: list[str] | None = None) -> int:
    args = build_parser().parse_args(argv)
    try:
        if args.command == "fetch":
            fetch_docset(args.set_name, resolve_path(str(args.output)), args.force, args.crawl, max(1, int(args.max_pages)))
        elif args.command == "convert-pdf":
            convert_pdf(resolve_path(str(args.input)), resolve_path(str(args.output)) if args.output else None, args.format, args.tables)
        elif args.command == "index":
            build_index(resolve_path(str(args.input)), max(500, int(args.chunk_chars)))
        elif args.command == "search":
            search_chunks(resolve_path(str(args.input)), args.query, max(1, int(args.limit)), max(80, int(args.context)), args.document, args.output_json)
        else:
            raise DocToolError(f"Unsupported command: {args.command}")
        return 0
    except DocToolError as exc:
        print(f"doc_tool: {exc}", file=sys.stderr)
        return 2
    except KeyboardInterrupt:
        print("doc_tool: interrupted", file=sys.stderr)
        return 130


if __name__ == "__main__":
    raise SystemExit(main())
