"""Checks the HTML help builds and covers every dialog of CChat.exe."""
import html.parser
import importlib.util
import pathlib
import re
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parent.parent
CLIENT = ROOT / 'clients' / 'windows'
SPEC = importlib.util.spec_from_file_location('build_help', ROOT / 'scripts' / 'build-help.py')
build_help = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(build_help)


class Links(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.links, self.ids = [], set()

    def handle_starttag(self, tag, attrs):
        attrs = dict(attrs)
        if tag == 'a' and 'href' in attrs:
            self.links.append(attrs['href'])
        if 'id' in attrs:
            self.ids.add(attrs['id'])


class HelpTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp = tempfile.TemporaryDirectory()
        cls.out = pathlib.Path(cls.temp.name)
        build_help.build(CLIENT / 'help', cls.out)

    @classmethod
    def tearDownClass(cls):
        cls.temp.cleanup()

    def test_every_topic_is_generated(self):
        for name in build_help.ORDER:
            self.assertTrue((self.out / (name + '.html')).is_file(), name)
        self.assertTrue((self.out / 'help.css').is_file())

    def test_links_resolve(self):
        pages = {p.name: p for p in self.out.glob('*.html')}
        anchors = {}
        for name, page in pages.items():
            parser = Links()
            parser.feed(page.read_text(encoding='utf-8'))
            anchors[name] = (parser.ids, parser.links)
        for name, (_, links) in anchors.items():
            for link in links:
                if link.startswith('https://'):
                    self.assertTrue(link.startswith(build_help.PROJECT), (name, link))
                    continue
                page, _, fragment = link.partition('#')
                page = page or name
                self.assertIn(page, pages, (name, link))
                if fragment:
                    self.assertIn(fragment, anchors[page][0], (name, link))

    def test_every_dialog_has_a_topic(self):
        rc = (CLIENT / 'chat.rc').read_text(encoding='latin-1')
        dialogs = set(re.findall(r'^(IDD_\w+) DIALOG', rc, re.M))
        source = (CLIENT / 'helptopic.cpp').read_text(encoding='latin-1')
        mapped = dict(re.findall(r'\{ (IDD_\w+), "([a-z0-9-]+)" \}', source))
        self.assertEqual(sorted(dialogs - set(mapped)), [], 'dialogs without a help topic')
        self.assertEqual(sorted(set(mapped) - dialogs), [], 'help map names a dialog that no longer exists')
        for dialog, topic in mapped.items():
            self.assertIn(topic, build_help.ORDER, dialog)

    def test_no_32_bit_or_private_details(self):
        for page in self.out.glob('*.html'):
            text = page.read_text(encoding='utf-8')
            self.assertNotRegex(text, r'(?i)\b(x86|win32|32-bit)\b', page.name)
            self.assertNotRegex(text, r'[\w.+-]+@[\w-]+\.[\w.]+', page.name)

    def test_rejects_unsupported_markdown(self):
        with tempfile.TemporaryDirectory() as temp:
            with self.assertRaises(build_help.HelpError):
                build_help.convert('bad', '# Bad\n\n```\ncode\n```\n', set(build_help.ORDER))
            with self.assertRaises(build_help.HelpError):
                build_help.convert('bad', '# Bad\n\nSee [x](nowhere.html).\n', set(build_help.ORDER))
            with self.assertRaises(build_help.HelpError):
                build_help.convert('bad', '# Bad\n\nSee [x](https://example.com/).\n', set(build_help.ORDER))


if __name__ == '__main__':
    unittest.main()
