"""Generate Comic Chat: Reinked's HTML help from its Markdown topics.

    python scripts/build-help.py --output <dir> [--source clients/windows/help]

Each topic in clients/windows/help/<name>.md becomes <name>.html beside a
shared help.css. CChat.exe opens these from the Help folder next to it (F1
opens the topic for the dialog in front). The Markdown is a small subset:
headings, paragraphs, one-level bullet and numbered lists, pipe tables,
"> " notes, **bold**, *italic*, `code` and links to other topics (.html)
or to the project's GitHub pages.
"""
import argparse
import html
import pathlib
import re
import sys

PRODUCT = 'Comic Chat: Reinked'
PROJECT = 'https://github.com/devinkbrown/comic-chat-reinked'

# Navigation order. Every topic must appear here exactly once.
GROUPS = [
    ('Start here', ['index', 'getting-started', 'servers-and-sign-in']),
    ('Chatting', ['rooms', 'talking', 'members', 'comic-and-text-views', 'characters-and-backgrounds']),
    ('Making it yours', ['options', 'appearance', 'automation', 'flood-protection', 'scripts']),
    ('Onyx', ['onyx']),
    ('Reference', ['commands', 'keyboard-shortcuts', 'troubleshooting', 'about']),
]
ORDER = [name for _, names in GROUPS for name in names]


class HelpError(Exception):
    pass


def inline(text, topics, where):
    """Inline Markdown to HTML: code spans, links, bold, italic."""
    out = []
    pos = 0
    pattern = re.compile(r'`([^`]+)`|\[([^\]]+)\]\(([^)\s]+)\)')
    for m in pattern.finditer(text):
        out.append(emphasis(html.escape(text[pos:m.start()], quote=False)))
        if m.group(1) is not None:
            out.append('<code>' + html.escape(m.group(1), quote=False) + '</code>')
        else:
            label, target = m.group(2), m.group(3)
            check_link(target, topics, where)
            attrs = ' class="external"' if target.startswith('https://') else ''
            out.append('<a href="%s"%s>%s</a>' % (html.escape(target), attrs,
                                                  emphasis(html.escape(label, quote=False))))
        pos = m.end()
    out.append(emphasis(html.escape(text[pos:], quote=False)))
    return ''.join(out)


def emphasis(text):
    text = re.sub(r'\*\*(.+?)\*\*', r'<strong>\1</strong>', text)
    return re.sub(r'(?<![\w*])\*(?!\s)(.+?)(?<!\s)\*(?![\w*])', r'<em>\1</em>', text)


def check_link(target, topics, where):
    if target.startswith('https://'):
        if not (target == PROJECT or target.startswith(PROJECT + '/') or target.startswith(PROJECT + '#')):
            raise HelpError('%s: external links may only go to the project (%s)' % (where, target))
        return
    page = target.split('#', 1)[0]
    if not page.endswith('.html') or page[:-5] not in topics:
        raise HelpError('%s: link to an unknown topic: %s' % (where, target))


def slug(text):
    return re.sub(r'[^a-z0-9]+', '-', text.lower()).strip('-')


def convert(name, source, topics):
    """Return (title, body html, section list) for one topic."""
    lines = source.replace('\r\n', '\n').split('\n')
    title = None
    body = []
    sections = []
    i = 0

    def where():
        return '%s.md:%d' % (name, i + 1)

    def gather(first, indent=2):
        """A list item or paragraph and its continuation lines."""
        nonlocal i
        parts = [first.strip()]
        while i + 1 < len(lines) and lines[i + 1].startswith(' ' * indent) and lines[i + 1].strip():
            i += 1
            parts.append(lines[i].strip())
        return ' '.join(parts)

    while i < len(lines):
        line = lines[i]
        stripped = line.strip()
        if not stripped:
            i += 1
            continue
        if line.startswith('```') or line.startswith('~~~') or re.match(r'\s*<[a-zA-Z/!]', line):
            raise HelpError('%s: code fences and raw HTML are not supported' % where())
        heading = re.match(r'(#{1,3}) (.+)$', line)
        if heading:
            level, text = len(heading.group(1)), heading.group(2).strip()
            if level == 1:
                if title is not None:
                    raise HelpError('%s: a topic has one "# " title' % where())
                title = text
            else:
                anchor = slug(text)
                if level == 2:
                    sections.append((anchor, text))
                body.append('<h%d id="%s">%s</h%d>' % (level, anchor, inline(text, topics, where()), level))
            i += 1
            continue
        if title is None:
            raise HelpError('%s: the topic must start with "# Title"' % where())
        if line.startswith('> ') or line == '>':
            parts = []
            while i < len(lines) and (lines[i].startswith('> ') or lines[i] == '>'):
                parts.append(lines[i][2:].strip())
                i += 1
            body.append('<aside class="note"><p>%s</p></aside>' % inline(' '.join(parts), topics, where()))
            continue
        if line.startswith('|'):
            rows = []
            while i < len(lines) and lines[i].startswith('|'):
                rows.append([cell.strip() for cell in lines[i].strip().strip('|').split('|')])
                i += 1
            if len(rows) < 2 or not all(re.fullmatch(r':?-{3,}:?', c) for c in rows[1]):
                raise HelpError('%s: a table needs a header and a |---| separator row' % where())
            head, data = rows[0], rows[2:]
            html_rows = ['<thead><tr>' + ''.join('<th>%s</th>' % inline(c, topics, where()) for c in head) + '</tr></thead>']
            html_rows.append('<tbody>' + ''.join(
                '<tr>' + ''.join('<td>%s</td>' % inline(c, topics, where()) for c in row) + '</tr>'
                for row in data) + '</tbody>')
            body.append('<div class="table"><table>%s</table></div>' % ''.join(html_rows))
            continue
        bullet = re.match(r'- (.*)$', line)
        number = re.match(r'\d+\. (.*)$', line)
        if bullet or number:
            tag, marker = ('ul', r'- (.*)$') if bullet else ('ol', r'\d+\. (.*)$')
            items = []
            while i < len(lines):
                m = re.match(marker, lines[i])
                if not m:
                    break
                items.append('<li>%s</li>' % inline(gather(m.group(1)), topics, where()))
                i += 1
            body.append('<%s>%s</%s>' % (tag, ''.join(items), tag))
            continue
        if line.startswith(' '):
            raise HelpError('%s: unexpected indentation (nested lists are not supported)' % where())
        # A paragraph runs until a blank line or another block.
        parts = [stripped]
        while i + 1 < len(lines):
            nxt = lines[i + 1]
            if not nxt.strip() or re.match(r'(#{1,3} |> |\||- |\d+\. )', nxt) or nxt == '>':
                break
            i += 1
            parts.append(nxt.strip())
        body.append('<p>%s</p>' % inline(' '.join(parts), topics, where()))
        i += 1
    if title is None:
        raise HelpError('%s.md: empty topic' % name)
    return title, '\n'.join(body), sections


PAGE = '''<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<meta name="color-scheme" content="light dark">
<title>{title} - {product} Help</title>
<link rel="stylesheet" href="help.css">
</head>
<body>
<header class="masthead"><a href="index.html"><span class="mark" aria-hidden="true"></span>{product} Help</a></header>
<div class="layout">
<nav class="contents" aria-label="Help topics">
{nav}
</nav>
<main>
<article>
<h1>{title}</h1>
{toc}{body}
</article>
<footer class="pager">{pager}</footer>
</main>
</div>
</body>
</html>
'''


def build(source, output):
    source, output = pathlib.Path(source), pathlib.Path(output)
    found = sorted(p.stem for p in source.glob('*.md'))
    missing = [n for n in ORDER if n not in found]
    extra = [n for n in found if n not in ORDER]
    if missing or extra or len(set(ORDER)) != len(ORDER):
        raise HelpError('help topics and the navigation differ: missing %s, not in navigation %s' % (missing, extra))
    topics = set(ORDER)
    pages = {}
    for name in ORDER:
        text = (source / (name + '.md')).read_text(encoding='utf-8')
        pages[name] = convert(name, text, topics)

    output.mkdir(parents=True, exist_ok=True)
    written = []
    for index, name in enumerate(ORDER):
        title, body, sections = pages[name]
        nav = []
        for group, names in GROUPS:
            nav.append('<h2>%s</h2><ul>' % html.escape(group))
            for other in names:
                current = ' aria-current="page"' if other == name else ''
                nav.append('<li><a href="%s.html"%s>%s</a></li>' % (other, current, html.escape(pages[other][0])))
            nav.append('</ul>')
        toc = ''
        if len(sections) >= 3:
            toc = '<nav class="on-this-page" aria-label="On this page"><h2>On this page</h2><ul>%s</ul></nav>\n' % ''.join(
                '<li><a href="#%s">%s</a></li>' % (a, html.escape(t)) for a, t in sections if t != 'See also')
        pager = []
        if index > 0:
            prev = ORDER[index - 1]
            pager.append('<a class="prev" href="%s.html"><span>Previous</span>%s</a>' % (prev, html.escape(pages[prev][0])))
        if index + 1 < len(ORDER):
            nxt = ORDER[index + 1]
            pager.append('<a class="next" href="%s.html"><span>Next</span>%s</a>' % (nxt, html.escape(pages[nxt][0])))
        page = PAGE.format(title=html.escape(title), product=html.escape(PRODUCT), nav='\n'.join(nav),
                           toc=toc, body=body, pager=''.join(pager))
        target = output / (name + '.html')
        target.write_bytes(page.encode('utf-8'))
        written.append(target)
    css = pathlib.Path(__file__).with_name('help.css')
    (output / 'help.css').write_bytes(css.read_bytes())
    written.append(output / 'help.css')
    return written


def main(argv=None):
    root = pathlib.Path(__file__).resolve().parent.parent
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument('--source', default=str(root / 'clients' / 'windows' / 'help'))
    parser.add_argument('--output')
    parser.add_argument('--list', action='store_true', help='print the output file names and exit')
    args = parser.parse_args(argv)
    if args.list:
        print('\n'.join([n + '.html' for n in ORDER] + ['help.css']))
        return 0
    if not args.output:
        parser.error('--output is required')
    try:
        written = build(args.source, args.output)
    except HelpError as error:
        print('build-help: ' + str(error), file=sys.stderr)
        return 1
    print('build-help: wrote %d files to %s' % (len(written), args.output))
    return 0


if __name__ == '__main__':
    sys.exit(main())
