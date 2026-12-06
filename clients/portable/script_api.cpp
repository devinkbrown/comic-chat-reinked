// SPDX-License-Identifier: MIT
// The small libraries that Python, JavaScript, Java and Rust scripts use to
// talk to the client, and the starter script for each language. The client
// writes the libraries into the scripts folder when it starts.
#include "script_api.h"

namespace comic_script {

const char* const pythonLibrary = R"PY(# comicchat.py - the Comic Chat: Reinked script library for Python.
# The client writes this file when it starts; your changes to it are replaced.
#
#   import comicchat as cc
#
#   @cc.on("text")                  # also: action notice join part quit nick kick
#   def hello(e):                   #  topic invite ctcp raw connect disconnect
#       if e.text == "!hello":       #  input signal start, or "*" for everything
#           e.reply("Hello, " + e.nick + "!")
#
#   @cc.alias("hi")                 # typing /hi there runs this
#   def hi(args, e):
#       cc.say(e.channel, "Hi " + args)
#
#   cc.run()
#
# An event has: event, nick, user, host, target, channel, text, other (the new
# nick, the kicked nick, the CTCP request, the raw command...), params, me and
# network. Anything else reads as "".
import json
import sys
import threading
import traceback

_handlers = {}
_aliases = {}
_lock = threading.Lock()


class Event:
    def __init__(self, data):
        self.__dict__.update(data)

    def __getattr__(self, name):
        return ""

    def reply(self, text):
        say(self.channel or self.nick, text)


def _send(message):
    line = json.dumps(message, ensure_ascii=False)
    with _lock:
        sys.stdout.write(line + "\n")
        sys.stdout.flush()


def say(target, text):
    _send({"cmd": "say", "target": target, "text": str(text)})


def action(target, text):
    _send({"cmd": "action", "target": target, "text": str(text)})


def notice(target, text):
    _send({"cmd": "notice", "target": target, "text": str(text)})


def raw(line):
    """Sends one IRC line, such as raw("MODE #room +m")."""
    _send({"cmd": "raw", "line": str(line)})


def echo(text):
    """Shows a line only to you."""
    _send({"cmd": "echo", "text": str(text)})


def command(line):
    """Runs a command as if you typed it, such as command("/join #help")."""
    _send({"cmd": "command", "line": str(line)})


def on(event, handler=None):
    def register(fn):
        _handlers.setdefault(event.lower(), []).append(fn)
        return fn
    return register(handler) if handler else register


def alias(name, handler=None):
    def register(fn):
        _aliases[name.lower()] = fn
        _send({"cmd": "alias", "name": name.lower()})
        return fn
    return register(handler) if handler else register


def run():
    if hasattr(sys.stdin, "reconfigure"):
        sys.stdin.reconfigure(encoding="utf-8")
    for line in sys.stdin:
        try:
            data = json.loads(line)
        except ValueError:
            continue
        e = Event(data)
        try:
            if data.get("type") == "alias":
                fn = _aliases.get(str(data.get("name", "")).lower())
                if fn:
                    fn(data.get("args", ""), e)
            else:
                for fn in _handlers.get(str(data.get("event", "")).lower(), []) + _handlers.get("*", []):
                    fn(e)
        except Exception:
            traceback.print_exc()
            sys.stderr.flush()
)PY";

const char* const javascriptLibrary = R"JS(// comicchat.js - the Comic Chat: Reinked script library for JavaScript (Node.js).
// The client writes this file when it starts; your changes to it are replaced.
//
//   const cc = require('./comicchat');
//   cc.on('text', e => { if (e.text === '!hello') e.reply(`Hello, ${e.nick}!`); });
//   cc.alias('hi', (args, e) => cc.say(e.channel, 'Hi ' + args));
//
// Events: text action notice join part quit nick kick topic invite ctcp raw
// connect disconnect input signal start, or '*' for everything. An event has
// event, nick, user, host, target, channel, text, other, params, me, network.
'use strict';
const readline = require('readline');

const handlers = new Map();
const aliases = new Map();
let running = false;

function send(message) { process.stdout.write(JSON.stringify(message) + '\n'); }

exports.say = (target, text) => send({ cmd: 'say', target, text: String(text) });
exports.action = (target, text) => send({ cmd: 'action', target, text: String(text) });
exports.notice = (target, text) => send({ cmd: 'notice', target, text: String(text) });
exports.raw = line => send({ cmd: 'raw', line: String(line) });
exports.echo = text => send({ cmd: 'echo', text: String(text) });
exports.command = line => send({ cmd: 'command', line: String(line) });

exports.on = (event, handler) => {
  const key = event.toLowerCase();
  if (!handlers.has(key)) handlers.set(key, []);
  handlers.get(key).push(handler);
};

exports.alias = (name, handler) => {
  aliases.set(name.toLowerCase(), handler);
  send({ cmd: 'alias', name: name.toLowerCase() });
};

function wrap(data) {
  const e = new Proxy(data, { get: (t, k) => (k in t ? t[k] : '') });
  data.reply = text => exports.say(data.channel || data.nick, text);
  return e;
}

exports.run = () => {
  if (running) return;
  running = true;
  const input = readline.createInterface({ input: process.stdin });
  input.on('line', line => {
    let data;
    try { data = JSON.parse(line); } catch { return; }
    const e = wrap(data);
    try {
      if (data.type === 'alias') {
        const fn = aliases.get(String(data.name || '').toLowerCase());
        if (fn) fn(data.args || '', e);
      } else {
        for (const fn of [...(handlers.get(String(data.event || '').toLowerCase()) || []), ...(handlers.get('*') || [])]) fn(e);
      }
    } catch (error) {
      console.error(error && error.stack ? error.stack : String(error));
    }
  });
};

// Scripts that forget cc.run() still work.
setImmediate(() => exports.run());
)JS";

const char* const javaLibrary = R"JAVA(// ComicChat.java - the Comic Chat: Reinked script library for Java.
// The client writes this file when it starts; your changes to it are replaced.
//
//   public class Hello {
//       public static void main(String[] args) throws Exception {
//           ComicChat.on("text", e -> { if (e.text.equals("!hello")) e.reply("Hello, " + e.nick + "!"); });
//           ComicChat.alias("hi", (words, e) -> ComicChat.say(e.channel, "Hi " + words));
//           ComicChat.run();
//       }
//   }
//
// Events: text action notice join part quit nick kick topic invite ctcp raw
// connect disconnect input signal start, or "*" for everything.
import java.io.BufferedReader;
import java.io.FileDescriptor;
import java.io.FileOutputStream;
import java.io.InputStreamReader;
import java.io.PrintStream;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.function.BiConsumer;
import java.util.function.Consumer;

public final class ComicChat {
    private ComicChat() {}

    public static final class Event {
        public final Map<String, Object> data;
        public final String event, nick, user, host, target, channel, text, other, me, network, name, args;
        public final List<String> params = new ArrayList<>();

        Event(Map<String, Object> data) {
            this.data = data;
            event = get("event"); nick = get("nick"); user = get("user"); host = get("host");
            target = get("target"); channel = get("channel"); text = get("text"); other = get("other");
            me = get("me"); network = get("network"); name = get("name"); args = get("args");
            Object list = data.get("params");
            if (list instanceof List) for (Object item : (List<?>) list) params.add(String.valueOf(item));
        }

        public String get(String key) {
            Object value = data.get(key);
            return value == null ? "" : String.valueOf(value);
        }

        public void reply(String text) { say(channel.isEmpty() ? nick : channel, text); }
    }

    private static final Map<String, List<Consumer<Event>>> handlers = new HashMap<>();
    private static final Map<String, BiConsumer<String, Event>> aliases = new HashMap<>();
    private static final PrintStream out = new PrintStream(new FileOutputStream(FileDescriptor.out), true, StandardCharsets.UTF_8);

    public static void on(String event, Consumer<Event> handler) {
        handlers.computeIfAbsent(event.toLowerCase(), k -> new ArrayList<>()).add(handler);
    }

    public static void alias(String name, BiConsumer<String, Event> handler) {
        aliases.put(name.toLowerCase(), handler);
        send("{\"cmd\":\"alias\",\"name\":" + quote(name.toLowerCase()) + "}");
    }

    public static void say(String target, String text) { send(message("say", "target", target, "text", text)); }
    public static void action(String target, String text) { send(message("action", "target", target, "text", text)); }
    public static void notice(String target, String text) { send(message("notice", "target", target, "text", text)); }
    public static void raw(String line) { send(message("raw", "line", line)); }
    public static void echo(String text) { send(message("echo", "text", text)); }
    public static void command(String line) { send(message("command", "line", line)); }

    public static void run() throws java.io.IOException {
        BufferedReader in = new BufferedReader(new InputStreamReader(System.in, StandardCharsets.UTF_8));
        String line;
        while ((line = in.readLine()) != null) {
            Object parsed;
            try { parsed = new Parser(line).value(); } catch (RuntimeException error) { continue; }
            if (!(parsed instanceof Map)) continue;
            @SuppressWarnings("unchecked") Map<String, Object> data = (Map<String, Object>) parsed;
            Event e = new Event(data);
            try {
                if ("alias".equals(e.get("type"))) {
                    BiConsumer<String, Event> fn = aliases.get(e.name.toLowerCase());
                    if (fn != null) fn.accept(e.args, e);
                } else {
                    List<Consumer<Event>> list = new ArrayList<>(handlers.getOrDefault(e.event.toLowerCase(), List.of()));
                    list.addAll(handlers.getOrDefault("*", List.of()));
                    for (Consumer<Event> fn : list) fn.accept(e);
                }
            } catch (RuntimeException error) {
                error.printStackTrace();
            }
        }
    }

    private static synchronized void send(String json) { out.println(json); }

    private static String message(String cmd, String... pairs) {
        StringBuilder b = new StringBuilder("{\"cmd\":").append(quote(cmd));
        for (int i = 0; i + 1 < pairs.length; i += 2) b.append(',').append(quote(pairs[i])).append(':').append(quote(pairs[i + 1]));
        return b.append('}').toString();
    }

    static String quote(String s) {
        StringBuilder b = new StringBuilder("\"");
        for (char c : (s == null ? "" : s).toCharArray()) {
            switch (c) {
                case '"': b.append("\\\""); break;
                case '\\': b.append("\\\\"); break;
                case '\n': b.append("\\n"); break;
                case '\r': b.append("\\r"); break;
                case '\t': b.append("\\t"); break;
                default:
                    if (c < 0x20) b.append(String.format("\\u%04x", (int) c));
                    else b.append(c);
            }
        }
        return b.append('"').toString();
    }

    private static final class Parser {
        private final String s;
        private int at;
        Parser(String text) { s = text; }
        private void space() { while (at < s.length() && Character.isWhitespace(s.charAt(at))) at++; }
        Object value() {
            space();
            if (at >= s.length()) throw new IllegalArgumentException("end");
            char c = s.charAt(at);
            if (c == '{') {
                at++;
                Map<String, Object> map = new LinkedHashMap<>();
                space();
                if (at < s.length() && s.charAt(at) == '}') { at++; return map; }
                while (true) {
                    space();
                    String key = string();
                    space();
                    if (s.charAt(at++) != ':') throw new IllegalArgumentException(":");
                    map.put(key, value());
                    space();
                    char next = s.charAt(at++);
                    if (next == '}') return map;
                    if (next != ',') throw new IllegalArgumentException(",");
                }
            }
            if (c == '[') {
                at++;
                List<Object> list = new ArrayList<>();
                space();
                if (at < s.length() && s.charAt(at) == ']') { at++; return list; }
                while (true) {
                    list.add(value());
                    space();
                    char next = s.charAt(at++);
                    if (next == ']') return list;
                    if (next != ',') throw new IllegalArgumentException(",");
                }
            }
            if (c == '"') return string();
            int start = at;
            while (at < s.length() && ",}] \t".indexOf(s.charAt(at)) < 0) at++;
            String word = s.substring(start, at);
            return "null".equals(word) ? null : word;
        }
        private String string() {
            if (s.charAt(at++) != '"') throw new IllegalArgumentException("\"");
            StringBuilder b = new StringBuilder();
            while (true) {
                char c = s.charAt(at++);
                if (c == '"') return b.toString();
                if (c != '\\') { b.append(c); continue; }
                char e = s.charAt(at++);
                switch (e) {
                    case 'n': b.append('\n'); break;
                    case 'r': b.append('\r'); break;
                    case 't': b.append('\t'); break;
                    case 'b': b.append('\b'); break;
                    case 'f': b.append('\f'); break;
                    case 'u': b.append((char) Integer.parseInt(s.substring(at, at + 4), 16)); at += 4; break;
                    default: b.append(e);
                }
            }
        }
    }
}
)JAVA";

const char* const rustLibrary = R"RUST(// comicchat.rs - the Comic Chat: Reinked script library for Rust.
// The client writes this file when it starts; your changes to it are replaced.
//
//   mod comicchat;
//   fn main() {
//       let mut script = comicchat::Script::new();
//       script.on("text", |cc, e| if e.text == "!hello" { cc.reply(e, &format!("Hello, {}!", e.nick)) });
//       script.alias("hi", |cc, args, e| cc.say(&e.channel, &format!("Hi {}", args)));
//       script.run();
//   }
//
// Events: text action notice join part quit nick kick topic invite ctcp raw
// connect disconnect input signal start, or "*" for everything.
#![allow(dead_code)]
use std::collections::HashMap;
use std::io::{self, BufRead, Write};

#[derive(Clone, Debug, Default)]
pub struct Event {
    pub event: String,
    pub nick: String,
    pub user: String,
    pub host: String,
    pub target: String,
    pub channel: String,
    pub text: String,
    pub other: String,
    pub me: String,
    pub network: String,
    pub name: String,
    pub args: String,
    pub params: Vec<String>,
    pub fields: HashMap<String, String>,
}

pub struct Client;

impl Client {
    pub fn say(&self, target: &str, text: &str) { send(&message("say", &[("target", target), ("text", text)])); }
    pub fn action(&self, target: &str, text: &str) { send(&message("action", &[("target", target), ("text", text)])); }
    pub fn notice(&self, target: &str, text: &str) { send(&message("notice", &[("target", target), ("text", text)])); }
    pub fn raw(&self, line: &str) { send(&message("raw", &[("line", line)])); }
    pub fn echo(&self, text: &str) { send(&message("echo", &[("text", text)])); }
    pub fn command(&self, line: &str) { send(&message("command", &[("line", line)])); }
    pub fn reply(&self, e: &Event, text: &str) {
        let target = if e.channel.is_empty() { &e.nick } else { &e.channel };
        self.say(target, text);
    }
}

type Handler = Box<dyn FnMut(&Client, &Event)>;
type AliasHandler = Box<dyn FnMut(&Client, &str, &Event)>;

pub struct Script {
    handlers: Vec<(String, Handler)>,
    aliases: Vec<(String, AliasHandler)>,
}

impl Script {
    pub fn new() -> Self { Script { handlers: Vec::new(), aliases: Vec::new() } }

    pub fn on<F: FnMut(&Client, &Event) + 'static>(&mut self, event: &str, handler: F) {
        self.handlers.push((event.to_lowercase(), Box::new(handler)));
    }

    pub fn alias<F: FnMut(&Client, &str, &Event) + 'static>(&mut self, name: &str, handler: F) {
        let key = name.to_lowercase();
        send(&message("alias", &[("name", &key)]));
        self.aliases.push((key, Box::new(handler)));
    }

    pub fn run(mut self) {
        let client = Client;
        let stdin = io::stdin();
        for line in stdin.lock().lines() {
            let line = match line { Ok(l) => l, Err(_) => break };
            let value = match Parser::new(&line).value() { Some(v) => v, None => continue };
            let map = match value { Value::Object(m) => m, _ => continue };
            let e = event_of(&map);
            if e.fields.get("type").map(|t| t == "alias").unwrap_or(false) {
                let key = e.name.to_lowercase();
                for (name, handler) in self.aliases.iter_mut() {
                    if *name == key { handler(&client, &e.args, &e); }
                }
            } else {
                let key = e.event.to_lowercase();
                for (name, handler) in self.handlers.iter_mut() {
                    if *name == key || name == "*" { handler(&client, &e); }
                }
            }
        }
    }
}

fn event_of(map: &[(String, Value)]) -> Event {
    let mut e = Event::default();
    for (key, value) in map {
        match value {
            Value::Text(text) => { e.fields.insert(key.clone(), text.clone()); }
            Value::List(items) if key == "params" => {
                e.params = items.iter().filter_map(|v| if let Value::Text(t) = v { Some(t.clone()) } else { None }).collect();
            }
            _ => {}
        }
    }
    let get = |k: &str| e.fields.get(k).cloned().unwrap_or_default();
    Event {
        event: get("event"), nick: get("nick"), user: get("user"), host: get("host"), target: get("target"),
        channel: get("channel"), text: get("text"), other: get("other"), me: get("me"), network: get("network"),
        name: get("name"), args: get("args"), params: e.params.clone(), fields: e.fields.clone(),
    }
}

fn send(json: &str) {
    let stdout = io::stdout();
    let mut out = stdout.lock();
    let _ = writeln!(out, "{}", json);
    let _ = out.flush();
}

fn quote(text: &str) -> String {
    let mut out = String::from("\"");
    for c in text.chars() {
        match c {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => out.push_str(&format!("\\u{:04x}", c as u32)),
            c => out.push(c),
        }
    }
    out.push('"');
    out
}

fn message(cmd: &str, pairs: &[(&str, &str)]) -> String {
    let mut out = format!("{{\"cmd\":{}", quote(cmd));
    for (key, value) in pairs { out.push_str(&format!(",{}:{}", quote(key), quote(value))); }
    out.push('}');
    out
}

enum Value { Text(String), List(Vec<Value>), Object(Vec<(String, Value)>), Null }

struct Parser<'a> { s: &'a [u8], at: usize }

impl<'a> Parser<'a> {
    fn new(text: &'a str) -> Self { Parser { s: text.as_bytes(), at: 0 } }
    fn space(&mut self) { while self.at < self.s.len() && (self.s[self.at] as char).is_whitespace() { self.at += 1; } }
    fn value(&mut self) -> Option<Value> {
        self.space();
        match *self.s.get(self.at)? {
            b'{' => {
                self.at += 1;
                let mut items = Vec::new();
                self.space();
                if self.s.get(self.at) == Some(&b'}') { self.at += 1; return Some(Value::Object(items)); }
                loop {
                    self.space();
                    let key = self.string()?;
                    self.space();
                    if *self.s.get(self.at)? != b':' { return None; }
                    self.at += 1;
                    let value = self.value()?;
                    items.push((key, value));
                    self.space();
                    let next = *self.s.get(self.at)?;
                    self.at += 1;
                    if next == b'}' { return Some(Value::Object(items)); }
                    if next != b',' { return None; }
                }
            }
            b'[' => {
                self.at += 1;
                let mut items = Vec::new();
                self.space();
                if self.s.get(self.at) == Some(&b']') { self.at += 1; return Some(Value::List(items)); }
                loop {
                    items.push(self.value()?);
                    self.space();
                    let next = *self.s.get(self.at)?;
                    self.at += 1;
                    if next == b']' { return Some(Value::List(items)); }
                    if next != b',' { return None; }
                }
            }
            b'"' => Some(Value::Text(self.string()?)),
            _ => {
                let start = self.at;
                while self.at < self.s.len() && !b",}] \t".contains(&self.s[self.at]) { self.at += 1; }
                let word = String::from_utf8_lossy(&self.s[start..self.at]).to_string();
                Some(if word == "null" { Value::Null } else { Value::Text(word) })
            }
        }
    }
    fn string(&mut self) -> Option<String> {
        if *self.s.get(self.at)? != b'"' { return None; }
        self.at += 1;
        let mut bytes = Vec::new();
        loop {
            let c = *self.s.get(self.at)?;
            self.at += 1;
            match c {
                b'"' => return Some(String::from_utf8_lossy(&bytes).to_string()),
                b'\\' => {
                    let e = *self.s.get(self.at)?;
                    self.at += 1;
                    match e {
                        b'n' => bytes.push(b'\n'),
                        b'r' => bytes.push(b'\r'),
                        b't' => bytes.push(b'\t'),
                        b'b' => bytes.push(8),
                        b'f' => bytes.push(12),
                        b'u' => {
                            let hex = std::str::from_utf8(self.s.get(self.at..self.at + 4)?).ok()?;
                            self.at += 4;
                            let mut code = u32::from_str_radix(hex, 16).ok()?;
                            if (0xD800..0xDC00).contains(&code) && self.s.get(self.at) == Some(&b'\\') {
                                let low = std::str::from_utf8(self.s.get(self.at + 2..self.at + 6)?).ok()?;
                                let low = u32::from_str_radix(low, 16).ok()?;
                                self.at += 6;
                                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
                            }
                            let ch = char::from_u32(code).unwrap_or('\u{FFFD}');
                            let mut buf = [0u8; 4];
                            bytes.extend_from_slice(ch.encode_utf8(&mut buf).as_bytes());
                        }
                        other => bytes.push(other),
                    }
                }
                other => bytes.push(other),
            }
        }
    }
}
)RUST";

std::string starterScript(const std::string& language, const std::string& stem) {
    if (language == "mIRC")
        return "; " + stem + ".mrc - a Comic Chat: Reinked mIRC script.\n"
               "; Say !hello in a room and this script answers. Type /greet nick to welcome someone.\n"
               "\n"
               "on *:TEXT:!hello:#:{\n"
               "  msg # Hello, $nick $+ !\n"
               "}\n"
               "\n"
               "alias greet {\n"
               "  if ($1 == $null) { echo -a Usage: /greet nick | return }\n"
               "  msg # Welcome, $1 $+ !\n"
               "}\n";
    if (language == "Python")
        return "# " + stem + ".py - a Comic Chat: Reinked Python script.\n"
               "# Say !hello in a room and this script answers. Type /hi to say hi to everyone.\n"
               "import comicchat as cc\n"
               "\n"
               "\n"
               "@cc.on(\"text\")\n"
               "def hello(e):\n"
               "    if e.text.strip().lower() == \"!hello\":\n"
               "        e.reply(\"Hello, \" + e.nick + \"!\")\n"
               "\n"
               "\n"
               "@cc.alias(\"hi\")\n"
               "def hi(args, e):\n"
               "    cc.say(e.channel, \"Hi \" + (args or \"everyone\") + \"!\")\n"
               "\n"
               "\n"
               "cc.run()\n";
    if (language == "JavaScript")
        return "// " + stem + ".js - a Comic Chat: Reinked JavaScript script (Node.js).\n"
               "// Say !hello in a room and this script answers. Type /hi to say hi to everyone.\n"
               "const cc = require('./comicchat');\n"
               "\n"
               "cc.on('text', e => {\n"
               "  if (e.text.trim().toLowerCase() === '!hello') e.reply(`Hello, ${e.nick}!`);\n"
               "});\n"
               "\n"
               "cc.alias('hi', (args, e) => cc.say(e.channel, `Hi ${args || 'everyone'}!`));\n";
    if (language == "Java")
        return "// " + stem + ".java - a Comic Chat: Reinked Java script.\n"
               "// Say !hello in a room and this script answers. Type /hi to say hi to everyone.\n"
               "public class " + stem + " {\n"
               "    public static void main(String[] args) throws Exception {\n"
               "        ComicChat.on(\"text\", e -> {\n"
               "            if (e.text.trim().equalsIgnoreCase(\"!hello\")) e.reply(\"Hello, \" + e.nick + \"!\");\n"
               "        });\n"
               "        ComicChat.alias(\"hi\", (words, e) -> ComicChat.say(e.channel, \"Hi \" + (words.isEmpty() ? \"everyone\" : words) + \"!\"));\n"
               "        ComicChat.run();\n"
               "    }\n"
               "}\n";
    if (language == "Rust")
        return "// " + stem + ".rs - a Comic Chat: Reinked Rust script.\n"
               "// Say !hello in a room and this script answers. Type /hi to say hi to everyone.\n"
               "mod comicchat;\n"
               "\n"
               "fn main() {\n"
               "    let mut script = comicchat::Script::new();\n"
               "    script.on(\"text\", |cc, e| {\n"
               "        if e.text.trim().eq_ignore_ascii_case(\"!hello\") {\n"
               "            cc.reply(e, &format!(\"Hello, {}!\", e.nick));\n"
               "        }\n"
               "    });\n"
               "    script.alias(\"hi\", |cc, args, e| {\n"
               "        let who = if args.is_empty() { \"everyone\" } else { args };\n"
               "        cc.say(&e.channel, &format!(\"Hi {}!\", who));\n"
               "    });\n"
               "    script.run();\n"
               "}\n";
    return {};
}

} // namespace comic_script
