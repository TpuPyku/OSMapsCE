"""Russian names for places without name:ru (the user 2026-12-13: with the Russian interface the map and the search
fully Russian): a Cyrillic transliteration of the local name - Latin, Georgian, Armenian, Greek letters by the table
here; Cyrillic (Ukrainian, Belarusian...) as it is; any other script - the place's Latin name (name:latin, name:en)
transliterated, else the local name as it is.

One table, two programs: make_search.py (the regions' search index) uses ru_name() here; OSMapsCE's translit.cpp
(the map's labels) the same table generated as translit.inc:

    python translit.py ../native_osm/translit.inc

The rules: the longest one matching at a place wins; '^' first - only at a word's start; letters compared by fold()
(their small form); a piece from a capital letter - its first letter capital; Georgian has no capitals - a word's
first letter made one. Both programs check test/translit_cases.txt.
"""
import sys

RULES = [
    # Latin: several letters
    ('shch', 'щ'), ('tsch', 'ч'), ('sch', 'ш'), ('sh', 'ш'), ('ch', 'ч'), ('zh', 'ж'), ('kh', 'х'), ('ts', 'ц'),
    ('tz', 'ц'), ('ph', 'ф'), ('th', 'т'), ('ck', 'к'), ('qu', 'кв'), ('ce', 'це'), ('ci', 'ци'), ('cy', 'ци'),
    ('ya', 'я'), ('yu', 'ю'), ('yo', 'ё'), ('ye', 'е'), ('ja', 'я'), ('ju', 'ю'), ('jo', 'йо'), ('je', 'е'), ('jä', 'я'), ('jü', 'ю'),
    ('ai', 'ай'), ('ay', 'ай'), ('ei', 'ей'), ('ey', 'ей'), ('oi', 'ой'), ('oy', 'ой'), ('iy', 'ий'), ('uy', 'уй'),
    ('^e', 'э'), ('^ä', 'э'), ('^ö', 'э'),
    # Latin: one letter
    ('a', 'а'), ('b', 'б'), ('c', 'к'), ('d', 'д'), ('e', 'е'), ('f', 'ф'), ('g', 'г'), ('h', 'х'), ('i', 'и'),
    ('j', 'й'), ('k', 'к'), ('l', 'л'), ('m', 'м'), ('n', 'н'), ('o', 'о'), ('p', 'п'), ('q', 'к'), ('r', 'р'),
    ('s', 'с'), ('t', 'т'), ('u', 'у'), ('v', 'в'), ('w', 'в'), ('x', 'кс'), ('y', 'и'), ('z', 'з'),
    ('à', 'а'), ('á', 'а'), ('â', 'а'), ('ã', 'а'), ('ä', 'я'), ('å', 'о'), ('æ', 'э'), ('ç', 'ч'), ('è', 'е'),
    ('é', 'е'), ('ê', 'е'), ('ë', 'е'), ('ì', 'и'), ('í', 'и'), ('î', 'и'), ('ï', 'и'), ('ñ', 'нь'), ('ò', 'о'),
    ('ó', 'о'), ('ô', 'о'), ('õ', 'о'), ('ö', 'ё'), ('ø', 'ё'), ('ù', 'у'), ('ú', 'у'), ('û', 'у'), ('ü', 'ю'),
    ('ý', 'и'), ('ÿ', 'и'), ('ß', 'сс'), ('ā', 'а'), ('ă', 'а'), ('ą', 'а'), ('ć', 'ч'), ('č', 'ч'), ('ď', 'д'),
    ('đ', 'дж'), ('ē', 'е'), ('ė', 'е'), ('ę', 'е'), ('ě', 'е'), ('ğ', 'г'), ('ī', 'и'), ('į', 'и'), ('ı', 'ы'),
    ('ķ', 'к'), ('ĺ', 'л'), ('ļ', 'л'), ('ľ', 'л'), ('ł', 'л'), ('ń', 'нь'), ('ņ', 'н'), ('ň', 'н'), ('ō', 'о'),
    ('ő', 'ё'), ('ŕ', 'р'), ('ř', 'рж'), ('ś', 'сь'), ('ş', 'ш'), ('š', 'ш'), ('ţ', 'ц'), ('ť', 'т'), ('ū', 'у'),
    ('ů', 'у'), ('ű', 'ю'), ('ų', 'у'), ('ź', 'зь'), ('ż', 'ж'), ('ž', 'ж'), ('ș', 'ш'), ('ț', 'ц'),
    # Georgian
    ('ა', 'а'), ('ბ', 'б'), ('გ', 'г'), ('დ', 'д'), ('ე', 'е'), ('ვ', 'в'), ('ზ', 'з'), ('თ', 'т'), ('ი', 'и'),
    ('კ', 'к'), ('ლ', 'л'), ('მ', 'м'), ('ნ', 'н'), ('ო', 'о'), ('პ', 'п'), ('ჟ', 'ж'), ('რ', 'р'), ('ს', 'с'),
    ('ტ', 'т'), ('უ', 'у'), ('ფ', 'п'), ('ქ', 'к'), ('ღ', 'г'), ('ყ', 'к'), ('შ', 'ш'), ('ჩ', 'ч'), ('ც', 'ц'),
    ('ძ', 'дз'), ('წ', 'ц'), ('ჭ', 'ч'), ('ხ', 'х'), ('ჯ', 'дж'), ('ჰ', 'х'),
    # Armenian
    ('ու', 'у'), ('յու', 'ю'), ('յա', 'я'), ('^ո', 'во'),
    ('ա', 'а'), ('բ', 'б'), ('գ', 'г'), ('դ', 'д'), ('ե', 'е'), ('զ', 'з'), ('է', 'э'), ('ը', 'ы'), ('թ', 'т'),
    ('ժ', 'ж'), ('ի', 'и'), ('լ', 'л'), ('խ', 'х'), ('ծ', 'ц'), ('կ', 'к'), ('հ', 'х'), ('ձ', 'дз'), ('ղ', 'г'),
    ('ճ', 'ч'), ('մ', 'м'), ('յ', 'й'), ('ն', 'н'), ('շ', 'ш'), ('ո', 'о'), ('չ', 'ч'), ('պ', 'п'), ('ջ', 'дж'),
    ('ռ', 'р'), ('ս', 'с'), ('վ', 'в'), ('տ', 'т'), ('ր', 'р'), ('ց', 'ц'), ('ւ', 'в'), ('փ', 'п'), ('ք', 'к'),
    ('օ', 'о'), ('ֆ', 'ф'), ('և', 'ев'),
    # Greek
    ('ου', 'у'), ('ού', 'у'), ('αι', 'е'), ('αί', 'е'), ('ει', 'и'), ('εί', 'и'), ('οι', 'и'), ('οί', 'и'),
    ('αυ', 'ав'), ('αύ', 'ав'), ('ευ', 'ев'), ('εύ', 'ев'), ('^μπ', 'б'), ('μπ', 'мб'), ('^ντ', 'д'), ('ντ', 'нд'),
    ('^γκ', 'г'), ('γκ', 'нг'), ('γγ', 'нг'), ('τσ', 'ц'), ('τζ', 'дз'),
    ('α', 'а'), ('β', 'в'), ('γ', 'г'), ('δ', 'д'), ('ε', 'е'), ('ζ', 'з'), ('η', 'и'), ('θ', 'ф'), ('ι', 'и'),
    ('κ', 'к'), ('λ', 'л'), ('μ', 'м'), ('ν', 'н'), ('ξ', 'кс'), ('ο', 'о'), ('π', 'п'), ('ρ', 'р'), ('σ', 'с'),
    ('ς', 'с'), ('τ', 'т'), ('υ', 'и'), ('φ', 'ф'), ('χ', 'х'), ('ψ', 'пс'), ('ω', 'о'), ('ά', 'а'), ('έ', 'е'),
    ('ή', 'и'), ('ί', 'и'), ('ό', 'о'), ('ύ', 'и'), ('ώ', 'о'), ('ϊ', 'и'), ('ϋ', 'и'), ('ΐ', 'и'), ('ΰ', 'и'),
]


SPECIAL = {0x130: 'i', 0x178: 'ÿ', 0x386: 'ά', 0x388: 'έ', 0x389: 'ή', 0x38A: 'ί', 0x38C: 'ό', 0x38E: 'ύ', 0x38F: 'ώ'}


def fold(c):
    """A letter's small form (by ranges: the same in translit.cpp, not Python's lower())."""
    o = ord(c)
    if o in SPECIAL:
        return SPECIAL[o]
    if 0x41 <= o <= 0x5A or (0xC0 <= o <= 0xDE and o != 0xD7) or 0x391 <= o <= 0x3AB and o != 0x3A2 or \
            0x410 <= o <= 0x42F:
        return chr(o + 0x20)
    if 0x100 <= o <= 0x137 or 0x14A <= o <= 0x177 or 0x218 <= o <= 0x21B:
        return chr(o | 1)
    if 0x139 <= o <= 0x148 or 0x179 <= o <= 0x17E:
        return chr(o + (o & 1))
    if 0x531 <= o <= 0x556:
        return chr(o + 0x30)
    if 0x1C90 <= o <= 0x1CBA:   # (Georgian Mtavruli)
        return chr(o - 0x1C90 + 0x10D0)
    if 0x400 <= o <= 0x40F:
        return chr(o + 0x50)
    return c


def upper1(s):
    """The first letter of a Cyrillic piece capital."""
    o = ord(s[0])
    o = o - 0x20 if 0x430 <= o <= 0x44F else o - 0x50 if 0x450 <= o <= 0x45F else o
    return chr(o) + s[1:]


def ordered():
    """The rules as the table holds them: by the first letter, the longest first ('^' ones before the others)."""
    return sorted(RULES, key=lambda r: (ord(r[0].lstrip('^')[0]), -len(r[0].lstrip('^')), not r[0].startswith('^')))


TABLE = ordered()
FIRSTS = {r[0].lstrip('^')[0] for r in RULES}


def is_letter(c):
    return fold(c) in FIRSTS or 0x400 <= ord(c) <= 0x52F


def georgian(c):
    return 0x10D0 <= ord(c) <= 0x10FF or 0x1C90 <= ord(c) <= 0x1CBF


def translit(s):
    out, i = [], 0
    low = ''.join(fold(c) for c in s)
    while i < len(s):
        start = i == 0 or not is_letter(s[i - 1])
        rule = next((r for r in TABLE if (start or r[0][0] != '^') and low.startswith(r[0].lstrip('^'), i)), None)
        if not rule:
            out.append(s[i])
            i += 1
            continue
        piece = rule[1]
        if fold(s[i]) != s[i] or (start and georgian(s[i])):
            piece = upper1(piece)
        out.append(piece)
        i += len(rule[0].lstrip('^'))
    return ''.join(out)


def translatable(s):
    """Every letter Latin, Cyrillic, Greek, Armenian or Georgian (or none past them: digits, signs)."""
    for c in s:
        o = ord(c)
        if o >= 0x250 and not (0x370 <= o <= 0x3FF or 0x400 <= o <= 0x52F or 0x530 <= o <= 0x58F or
                               0x10A0 <= o <= 0x10FF or 0x1C90 <= o <= 0x1CBF or 0x2000 <= o <= 0x206F):
            return False
    return True


def ru_name(local, latin=''):
    """The place's name in Russian letters: the local one transliterated (Cyrillic as it is), else its Latin one."""
    if translatable(local):
        return translit(local)
    return translit(latin) if latin else local


def c_string(s):
    """A wide C string: ASCII letters as they are, else every letter as \\xNNNN (a hex letter after one would join it)."""
    if all(0x20 <= ord(c) < 0x7F and c not in '"\\' for c in s):
        return 'L"' + s + '"'
    return 'L"' + ''.join('\\x%04X' % ord(c) for c in s) + '"'


def inc():
    """translit.inc: the table for translit.cpp ({ "the letters", "the Russian", only at a word's start })."""
    lines = ['// translit.inc - generated by offline/translit.py from its RULES: do not edit (python translit.py <this>)',
             '// { the letters (small), the Russian, only at a word\'s start }, by the first letter, the longest first']
    for src, dst in TABLE:
        lines.append('{ %s, %s, %d },' % (c_string(src.lstrip('^')), c_string(dst), src.startswith('^')))
    return '\r\n'.join(lines) + '\r\n'


if __name__ == '__main__':
    with open(sys.argv[1], 'wb') as f:
        f.write(inc().encode('ascii'))
