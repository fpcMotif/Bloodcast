#!/usr/bin/env python3
"""Write emoji_data.blood from Unicode's own files (Unicode License, see THIRD_PARTY.md).

Run it again after a new Unicode version: raise EMOJI and UCD first. Nothing but the files is asked for.
"""
import json
import pathlib
import re
import unicodedata
import urllib.request

EMOJI, UCD = "18.0", "18.0.0"
TOOLS = "https://raw.githubusercontent.com/unicode-org/unicodetools/main/unicodetools/data"
CLDR = "https://raw.githubusercontent.com/unicode-org/cldr-json/main/cldr-json"
# From this version on a system may not have an emoji yet, so Bloodcast asks before it shows one.
RECENT = 14.0

GROUPS = {
    "Smileys & Emotion": "Smileys", "People & Body": "People", "Animals & Nature": "Animals & Nature", "Food & Drink": "Food & Drink",
    "Travel & Places": "Travel & Places", "Activities": "Activities", "Objects": "Objects", "Symbols": "Signs", "Flags": "Flags",
}

# Where several fit what is typed, these come first: from what people use the most to what they use often.
POPULAR = """
😂 ❤️ 🤣 👍 😭 🙏 😘 🥰 😍 😊 🔥
🎉 😁 💕 🥺 😅 ☺️ 🤦 🤷 🙄 😆 🤗 😉 🎂 🤔 👏 🙂 😳 🥳 😎 👌 💜 😔 💪 ✨ 💖 👀 😋 😏 😢 👉 💗 😩 💯 🌹 💞 🎈 💙 😃 😡
💐 😜 🙈 🤞 😄 🤤 🙌 🤪 ❣️ 😀 💋 💀 👇 💔 😌 💓 🤩 🙃 😬 😱 😴 🤭 😐 🌞 😒 😇 🌸 😈 🎶 ✌️ 🎊 🥵 😞 💚 ☀️ 🖤 💰 😚 👑 🎁 💥 🙋 ☹️ 😑 🥴 👈 💩 ✅
👋 🤮 😤 🤢 🌟 ❗ 😥 🌈 💛 😝 😫 😲 🖕 ‼️ 🔴 🌻 🤯 💃 👊 🤬 🏃 😕 👁️ ⚡ ☕ 🍀 💦 ⭐ 🦋 🤨 🌺 😹 🤘 🌷 💝 💤 🤝 🐰 😓 💘 🍻 😟 😣 🧐 😠 🤠 😻 🌙 😛 🤙 🙊 🚀 🍕 🍺 🐶 🐱 🌍 ⏰ 📌 📎
💡 📷 🎵 🏠 🚗 ✈️ 📅 📧 📞 💻 🔒 🔑 ⚠️ ❌ ❓ ➕ ➡️ ⬅️ ⬆️ ⬇️ ✔️ 🏆 ⚽ 🍔 🍎 🍷 🥂 🌧️ ❄️ 🌊 🌴 👶 👻 🎃 🎄 🐛 🔧 📝 📈 🗑️ 🔗 💬 🧠 🤖 👨‍💻 👩‍💻 🧑‍💻 🇺🇸 🇬🇧 🇪🇺 🏳️‍🌈
""".strip().splitlines()

POPULAR_SYMBOLS = "→ ← ↑ ↓ ⇒ ≈ ≠ ≤ ≥ ± × ÷ √ ∞ ∑ ∆ ½ ¼ ¾ ⅓ ° € £ ¥ … – — • · « » © ® ™ ✓ ✗ ★ ☆ ♥ ⌘ ⌥ ⌃ ⇧ ⏎ ⌫ ² ³ π α β Σ Ω § ¶ ■ ● ▲ ▼".split()

# What people look for and Unicode's keywords leave out.
ALSO = {
    "🙂": ":) :-)", "😃": ":D :-D", "😉": ";) ;-)", "🙁": ":( :-(", "😢": ":'( ;(", "😛": ":P :-P", "😮": ":o :-o", "😕": ":/ :-/", "😐": ":| :-|", "😎": "B) 8)", "😆": "xD",
    "❤️": "<3", "💔": "</3", "😑": "-_-", "😘": ":* :-*", "🙌": "\\o/", "😠": ">:(", "😇": "O:)", "🤷": "shrug idk",
    "🎉": "tada congrats congratulations", "🚀": "ship launch deploy", "🐛": "debug", "👀": "looking lgtm", "🙏": "please thanks thank you",
    "👍": "thumbsup ok approve", "👎": "thumbsdown", "🤦": "facepalm", "💯": "hundred percent", "🔥": "awesome", "✅": "done yes ok tick", "❌": "no wrong cross",
    "🗑️": "trash bin delete remove", "🔧": "fix settings", "📝": "note write docs", "⚠️": "warn careful", "🖕": "fuck rude", "💩": "shit",
    "🥹": "aww touched", "🫡": "yes sir", "🫠": "melt", "🥲": "bittersweet", "🫶": "heart hands", "💀": "dead lmao", "🤌": "italian chef", "☕": "java break", "✨": "ai new",
    "🇬🇧": "uk britain england", "🇺🇸": "usa america us", "🇪🇺": "eu europe", "🇰🇷": "korea", "🇨🇿": "czech republic", "🇹🇷": "turkey", "🇳🇱": "holland",
}

# Plain characters: a section, then lines of characters. Names and words come from Unicode, unless given in NAMES.
SYMBOLS = {
    "Arrows": "→ ← ↑ ↓ ↔ ↕ ↗ ↘ ↙ ↖ ⇒ ⇐ ⇑ ⇓ ⇔ ⇕ ⇗ ⇘ ⇙ ⇖ ↦ ↤ ↥ ↧ ⟶ ⟵ ⟷ ⟹ ⟸ ⟺ ⟼ ↩ ↪ ↰ ↱ ↲ ↳ ↴ ↵ ↶ ↷ ↺ ↻ ⟲ ⟳ ↫ ↬ ↝ ↜ ↭ ⇝ ⇜ ↠ ↞ ↟ ↡ ↣ ↢ ⇀ ⇁ ↼ ↽ ↾ ↿ ⇂ ⇃ ⇄ ⇆ ⇅ ⇵ ⇉ ⇇ ⇈ ⇊ ⇌ ⇋ ↛ ↚ ↮ ⇏ ⇍ ⇎ ⇢ ⇠ ⇡ ⇣ ⇨ ⇦ ⇧ ⇩ ➔ ➜ ➝ ➞ ➤ ➢ ➣ ↯ ⇤ ⇥ ↹ ⇞ ⇟ ⇪",
    "Math": "+ − × ÷ ± ∓ = ≠ ≈ ≡ ≢ ≅ ≃ ∼ ∝ < > ≤ ≥ ≪ ≫ ≮ ≯ ≰ ≱ ∞ √ ∛ ∜ ∑ ∏ ∐ ∫ ∬ ∭ ∮ ∂ ∇ ∆ ∈ ∉ ∋ ∌ ∅ ⊂ ⊃ ⊄ ⊅ ⊆ ⊇ ⊈ ⊉ ⊊ ⊋ ∪ ∩ ∖ ∀ ∃ ∄ ¬ ∧ ∨ ⊻ ⊼ ⊽ ⊤ ⊥ ⊢ ⊣ ⊨ ∴ ∵ ∎ ∘ ∙ ⋅ ∗ ⋆ ⊕ ⊖ ⊗ ⊘ ⊙ ⊞ ⊟ ⊠ ⊡ ∥ ∦ ∠ ∡ ∟ ⊾ △ ℝ ℕ ℤ ℚ ℂ ℙ ℍ ℵ ℏ ℓ ℘ ℜ ℑ ℯ ⌈ ⌉ ⌊ ⌋ ⟨ ⟩ ⟦ ⟧ ‖ ⋯ ⋮ ⋱ ⋰ ≺ ≻ ≼ ≽ ≐ ≔ ≕ ≜ ≝ ≟ ⋈ ⋉ ⋊ % ‰ ‱ ° ′ ″ ‴",
    "Numbers": "½ ⅓ ⅔ ¼ ¾ ⅕ ⅖ ⅗ ⅘ ⅙ ⅚ ⅛ ⅜ ⅝ ⅞ ⅐ ⅑ ⅒ ⁄ ⁰ ¹ ² ³ ⁴ ⁵ ⁶ ⁷ ⁸ ⁹ ⁺ ⁻ ⁼ ⁽ ⁾ ⁿ ⁱ ₀ ₁ ₂ ₃ ₄ ₅ ₆ ₇ ₈ ₉ ₊ ₋ ₌ ₍ ₎ ₙ ₓ ① ② ③ ④ ⑤ ⑥ ⑦ ⑧ ⑨ ⑩ ❶ ❷ ❸ ❹ ❺ ❻ ❼ ❽ ❾ ❿ Ⅰ Ⅱ Ⅲ Ⅳ Ⅴ Ⅵ Ⅶ Ⅷ Ⅸ Ⅹ Ⅺ Ⅻ Ⅼ Ⅽ Ⅾ Ⅿ № ª º",
    "Currency": "$ € £ ¥ ¢ ₹ ₩ ₽ ₿ ₺ ₴ ₦ ₫ ₪ ₱ ฿ ₡ ₲ ₵ ₸ ₼ ₾ ₮ ₭ ₨ ₣ ₤ ₧ ₳ ƒ ¤",
    "Punctuation": "– — … • · ‣ ‘ ’ “ ” ‚ „ ‹ › « » ¡ ¿ ‽ ⸮ § ¶ † ‡ © ® ™ ℠ ℗ @ & # * ~ ^ ` ´ ¨ ¸ ¯ _ | ¦ \\ / { } [ ] ( ) ※ ⁂ ⁎ ⁕ ⁑ ‑ ― ‿ ⁀ 「 」 『 』 【 】 《 》 〈 〉 〜",
    "Shapes": "■ □ ▪ ▫ ▢ ▣ ▬ ▭ ▮ ▯ ▲ △ ▴ ▵ ▶ ▷ ▸ ▹ ▼ ▽ ▾ ▿ ◀ ◁ ◂ ◃ ◆ ◇ ◈ ◊ ● ○ ◉ ◎ ◌ ◐ ◑ ◒ ◓ ◔ ◕ ◖ ◗ ◦ ◯ ⬡ ⬢ ⬟ ⬠ ★ ☆ ✦ ✧ ✩ ✪ ✫ ✬ ✭ ✮ ✯ ✰ ✱ ✲ ✳ ✴ ✵ ✶ ✷ ✸ ✹ ✺ ✻ ✼ ✽ ❀ ❁ ❂ ❃ ❄ ❅ ❆ ❇ ❈ ❉ ❊ ❋ ☀ ☁ ☂ ☃ ☾ ☽ ☼ ♠ ♥ ♦ ♣ ♤ ♡ ♢ ♧ ♩ ♪ ♫ ♬ ♭ ♮ ♯ ♔ ♕ ♖ ♗ ♘ ♙ ♚ ♛ ♜ ♝ ♞ ♟ ✓ ✔ ✗ ✘ ☐ ☑ ☒ ☞ ☜ ☝ ☟ ☛ ☚ ✁ ✂ ✎ ✐ ✑ ✒ ✉ ☎ ☏ ✆ ❝ ❞ ❛ ❜ ❡ ❢ ❣ ❤ ❥ ❦ ❧ ░ ▒ ▓ █ ▀ ▄ ▌ ▐ ─ ━ │ ┃ ┌ ┐ └ ┘ ├ ┤ ┬ ┴ ┼ ═ ║ ╔ ╗ ╚ ╝ ╠ ╣ ╦ ╩ ╬ ╭ ╮ ╯ ╰",
    "Letters": "α β γ δ ε ζ η θ ι κ λ μ ν ξ ο π ρ σ ς τ υ φ χ ψ ω Α Β Γ Δ Ε Ζ Η Θ Ι Κ Λ Μ Ν Ξ Ο Π Ρ Σ Τ Υ Φ Χ Ψ Ω ϑ ϕ ϵ À Á Â Ã Ä Å Æ Ç È É Ê Ë Ì Í Î Ï Ð Ñ Ò Ó Ô Õ Ö Ø Œ Ù Ú Û Ü Ý Ÿ Þ ẞ à á â ã ä å æ ç è é ê ë ì í î ï ð ñ ò ó ô õ ö ø œ ù ú û ü ý ÿ þ ß Ā ā Ă ă Ą ą Ć ć Č č Ď ď Đ đ Ē ē Ę ę Ě ě Ğ ğ Ī ī İ ı Ł ł Ń ń Ň ň Ō ō Ő ő Ř ř Ś ś Ş ş Š š Ș ș Ť ť Ț ț Ū ū Ů ů Ű ű Ź ź Ż ż Ž ž ə ŋ ʃ ʒ µ ﬁ ﬂ",
    "Keyboard": "⌘ ⌥ ⌃ ⇧ ⎋ ⏎ ⌤ ⌫ ⌦ ⇪ ⇥ ⇤ ␣ ⏏ ⏻ ⏼ ⏾ ⌅ ⌧ ⎇ ⎈ ⌨ ⌂ ⌕ ⌗ ⌖ ⌚ ⌛ ⎗ ⎘ ⎙ ⍟ ⌬ ⌀ ⌁ ⏚ ℃ ℉ Ω ℧ Å ☢ ☣ ☠ ⚠ ⚡ ♻ ♲ ⚙ ⚛ ☤ ⚕ ♀ ♂ ⚥ ☯ ☮ ✝ ☪ ✡ ☸ ♿ ⚐ ⚑ ⚓ ⚔ ⚖ ℹ",
}
NAMES = {
    "→": "right arrow", "←": "left arrow", "↑": "up arrow", "↓": "down arrow", "↔": "left right arrow", "↕": "up down arrow", "↗": "up right arrow", "↘": "down right arrow",
    "↙": "down left arrow", "↖": "up left arrow", "⇒": "right double arrow", "⇐": "left double arrow", "⇑": "up double arrow", "⇓": "down double arrow", "⇔": "left right double arrow",
    "⌘": "command key", "⌥": "option key", "⌃": "control key", "⇧": "shift key", "⎋": "escape key", "⏎": "return key", "⌤": "enter key", "⌫": "delete key", "⌦": "forward delete key",
    "⇪": "caps lock key", "⇥": "tab key", "⇤": "back tab key", "␣": "space key", "⏏": "eject", "⏻": "power", "⏼": "power on off", "⏾": "sleep", "⎇": "alt key", "⎈": "helm",
    "✓": "check mark", "✔": "heavy check mark", "✗": "ballot x", "✘": "heavy ballot x", "+": "plus sign", "−": "minus sign", "¬": "not sign", "µ": "micro sign",
    "Ω": "ohm sign", "Å": "angstrom sign", "©": "copyright", "®": "registered", "™": "trademark", "∆": "increment", "ı": "dotless i", "№": "number sign numero",
    "ƒ": "florin", "⌕": "search", "⌗": "hash viewdata", "°": "degree sign", "·": "middle dot", "•": "bullet", "…": "ellipsis", "–": "en dash", "—": "em dash",
}
WORDS = {
    "→": "arrow then to next", "⇒": "implies then", "⇔": "iff if and only if equivalent", "✓": "tick yes done ok check", "✔": "tick yes done ok check", "✗": "cross no wrong", "✘": "cross no wrong",
    "≠": "not equal unequal", "≈": "approximately about almost", "≤": "less or equal", "≥": "greater or equal", "×": "times multiply", "÷": "divide", "√": "square root", "∞": "infinity",
    "∑": "sum sigma", "∏": "product pi", "∅": "empty set null", "∈": "in member belongs", "∴": "therefore", "°": "degrees temperature", "⌘": "cmd mac", "⌥": "alt mac", "⌃": "ctrl mac", "⏎": "enter newline",
    "⌫": "backspace", "⎋": "esc", "–": "range dash", "—": "dash", "…": "dots three", "·": "interpunct dot", "•": "dot list", "§": "paragraph law", "¶": "paragraph", "™": "tm", "€": "eur", "£": "gbp", "¥": "jpy cny",
    "₹": "inr", "₽": "rub", "₩": "krw", "₿": "btc crypto", "½": "half 1/2", "¼": "quarter 1/4", "¾": "three quarters 3/4", "⅓": "third 1/3", "⅔": "two thirds 2/3", "²": "squared", "³": "cubed", "№": "no nr", "★": "favorite",
    "↵": "return enter newline", "↩": "return enter back", "ß": "eszett", "−": "minus negative", "±": "plus minus", "␣": "blank", "⚠": "warning caution",
}
TONES = "\U0001F3FB\U0001F3FC\U0001F3FD\U0001F3FE\U0001F3FF"
# What a name or a list of words says without telling anything.
NOISE = {"the", "a", "of", "with", "and", "sign", "symbol", "character", "letter", "small", "capital"}


def get(url):
    with urllib.request.urlopen(url, timeout=60) as r:
        return r.read().decode()


def words_of(name, *lists):
    """Words that the name does not have already, in the order they come."""
    have = set(re.findall(r"[^\s,:()“”]+", name.lower()))
    out = []
    for word in " ".join(lists).split():
        # A digit alone finds the digit, and nothing that has to do with it.
        if word.lower() not in have and word not in NOISE and not re.fullmatch(r"\d", word):
            have.add(word.lower())
            out.append(word)
    return " ".join(out)


def record(text, name, words, flags):
    # The field for the flags is only there when there are some.
    return "\t".join([text, name[0].upper() + name[1:], words] + ([flags] if flags else []))


known = {}
for part, key in (("annotations", "annotations"), ("annotations-derived", "annotationsDerived")):
    folder = f"{CLDR}/cldr-{part}-full/{key}/en/annotations.json"
    known.update(json.loads(get(folder))[key]["annotations"])
popular = {e: 9 - 2 * i if i < 5 else 1 for i, line in enumerate(POPULAR) for e in line.split()}

tests = get(f"{TOOLS}/emoji/{EMOJI}/emoji-test.txt")
order, toned, late = [], {}, set()
group = ""
for line in tests.splitlines():
    if line.startswith("# group: "):
        group = line[9:]
    found = re.match(r"([0-9A-F ]+?)\s*; fully-qualified\s*# \S+ E([\d.]+) (.+)", line)
    if not found:
        continue
    text = "".join(chr(int(c, 16)) for c in found[1].split())
    tones = {c for c in text if c in TONES}
    if tones:
        # Two people of two tones each have a sequence of their own, which nobody finds in a list.
        if len(tones) == 1:
            plain = re.sub(f"[{TONES}]", "", text).replace("\ufe0f", "")
            toned.setdefault(plain, []).append(text)
            if float(found[2]) >= RECENT:
                late.add(plain)
    elif group in GROUPS:
        order.append((GROUPS[group], text, float(found[2]), found[3]))


def with_places(text):
    """The emoji with the first tone wherever one goes, after what a toned one leaves out."""
    kinds = toned.get(text.replace("\ufe0f", ""))
    if not kinds:
        return text
    assert len(kinds) == 5, text
    out, rest = "", text
    for c in kinds[0]:
        if c in TONES:
            # A tone says by itself that the emoji is a picture.
            if rest.startswith("\ufe0f"):
                out, rest = out + "\ufe0f", rest[1:]
            out += TONES[0]
        else:
            assert rest.startswith(c), text
            out, rest = out + c, rest[1:]
    assert rest == "", text
    for tone, want in zip(TONES, sorted(kinds)):
        assert out.replace("\ufe0f" + TONES[0], tone).replace(TONES[0], tone) == want, text
    assert out.replace(TONES[0], "") == text
    return out


lines, section = [], ""
for group, text, version, name in order:
    if group != section:
        lines.append(group)
        section = group
    about = known.get(text) or known.get(text.replace("\ufe0f", "")) or {}
    name = (about.get("tts") or [name])[0]
    if name.startswith("flag: "):
        code = "".join(chr(ord(c) - 0x1F1E6 + 97) for c in text) if ord(text[0]) in range(0x1F1E6, 0x1F200) else ""
        words = words_of(name, ALSO.get(text, ""), code)
    else:
        words = words_of(name, " ".join(about.get("default", [])), ALSO.get(text, ""))
    flags = ("?" if version >= RECENT else "!" if text.replace("\ufe0f", "") in late else "") + str(popular.pop(text, ""))
    lines.append(record(with_places(text), name, words, flags))
assert not popular, popular

ucd = {}
for line in get(f"{TOOLS}/ucd/{UCD}/UnicodeData.txt").splitlines():
    part = line.split(";")
    ucd[chr(int(part[0], 16))] = part[1].lower()
seen, listed = set(), {text for _, text, _, _ in order}
for section, chars in SYMBOLS.items():
    lines.append(section)
    for c in chars.split():
        c = unicodedata.normalize("NFC", c) if c not in "ΩÅ" else c
        # Some are pictures by themselves, and are here already.
        if c in seen or c in listed:
            continue
        seen.add(c)
        about = known.get(c, {})
        plain = ucd[c]
        name = NAMES.get(c) or (plain if section in ("Letters", "Numbers", "Shapes") else (about.get("tts") or [plain])[0])
        name = re.sub(r"^latin (small|capital) (letter|ligature) ", r"\1 ", name)
        name = re.sub(r"^greek (small|capital) letter ", r"\1 ", name)
        words = words_of(name, WORDS.get(c, ""), " ".join(about.get("default", [])), plain)
        lines.append(record(c, name, words, "3" if c in POPULAR_SYMBOLS else ""))

body = "\n".join(lines)
assert '"' not in body and lines[0] == "Smileys"
out = pathlib.Path(__file__).resolve().parent.parent / "emoji_data.blood"
out.write_text(f'''/// Every emoji and the symbols, with their names and the words that find them. From Unicode's emoji {EMOJI} list,
/// character data and CLDR annotations, Copyright (c) Unicode, Inc., Unicode License (see THIRD_PARTY.md).
/// Written by scripts/fetch-emoji.py; do not edit.
namespace bloodcast

/// A line for each: the text with 🏻 wherever a skin tone goes, its name, more words for it, and flags: `?` when a
/// system may not have it yet, `!` when it may lack only the skin tones, and a digit for how much it is used. A line
/// of one part opens a section.
pub const EMOJI_DATA: str = r"
{body}
"
''')
print(f"{len(order)} emoji and {len(seen)} symbols, {len(body.encode()) / 1000:.0f} KB")
