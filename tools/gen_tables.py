#!/usr/bin/env python3
"""Extract the decoded, pointer-free Leonida menu tables from its ELF image."""
import argparse
import math
import struct
import re
import subprocess
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
ELF = ROOT / 'raw/LeonidaMenu.elf'
SRC = ROOT / 'LeonidaMenu/src'
NOTES = ROOT / 'LeonidaMenu/notes/tables.md'

# Only layouts whose indexed fields have been identified are emitted here.
ROWS = {
    'kPlaces': ('PlaceRow', '<ffffIIII'),
    'kSecrets': ('PlaceRow', '<ffffIIII'),
    'kWdWords': ('WordRow', '<III'),
    'kWdNames': ('WordRow', '<III'),
    'kOutfitNames': ('OutfitNameRow', '<IIHH'),
    'kIconW': ('uint16_t', '<H'),
    'kIconTxd': ('uint64_t', '<Q'),
    'kShopCatHasLabel': ('uint32_t', '<I'),
    'kShopCatGeneric': ('uint32_t', '<I'),
    'kMenuSound': ('uint32_t', '<I'),
    'GTA6_HUD_SOUNDS': ('uint32_t', '<I'),
    'kPaintCat': ('uint32_t', '<I'),
    'kPaintLayers': ('uint32_t', '<I'),
    'kWdGroupOff': ('uint32_t', '<I'),
    'kWxWindHash': ('uint32_t', '<I'),
    'GTA6_CTL_DPAD_UP': ('uint32_t', '<I'),
    'GTA6_CTL_DPAD_DOWN': ('uint32_t', '<I'),
    'GTA6_CTL_DPAD_LEFT': ('uint32_t', '<I'),
    'GTA6_CTL_DPAD_RIGHT': ('uint32_t', '<I'),
    'GTA6_CTL_SQUARE': ('uint32_t', '<I'),
    'GTA6_CTL_CIRCLE': ('uint32_t', '<I'),
    'GTA6_CTL_CROSS': ('uint32_t', '<I'),
    'dbg_sample.bufs': ('uint64_t', '<Q'),
    'create_ped.k15c': ('uint32_t', '<I'),
    'wd_label.kTags': ('uint32_t', '<I'),
    'kBsCat': ('uint32_t', '<I'),
    'kWaterLookV': ('WaterLookRow', '<ffffff'),
    'esp_tick.kCos': ('float', '<f'),
    'kEspRgb': ('EspRgbRow', '<BBB'),
    'icons_style.tint': ('IconTintRow', '<Qdddddddd'),
    'pm_init.tint': ('TintTriple', '<ddd'),
    'kModels': ('ModelRow', '<IIIIII'),
    'kPlaceCats': ('CategoryRow', '<IHHI'),
    'kSecretCats': ('CategoryRow', '<IHHI'),
    'kModelCats': ('CategoryRow', '<IHHI'),
    'kVehClass': ('VehicleClassRow', '<HHI'),
    'kVeh': ('VehicleRow', '<IIIHH'),
    'kVehCat': ('VehicleCategoryRow', '<IHBB'),
    'kWdCats': ('WardrobeCategoryRow', '<IIIII'),
    'kPostFxA': ('EffectRow', '<II'),
    'kPostFxB': ('EffectRow', '<II'),
    'kPostFxC': ('EffectRow', '<II'),
}
# Relative-offset tables: the original stores signed offsets from the table
# base into .rodata.  Rebuilt images place the tables elsewhere, so these are
# emitted as ordinary pointer tables (the linker emits RELATIVE relocations).
REL_POINTERS = {
    'kIconUrl.rel': 'kIconUrl',
    'icons_style.mul.rel': 'icons_style_mul',
    'pm_init.url.rel': 'pm_init_url',
}
BLOBS = ('kWdText', 'kWdNameText', 'kPlaceText', 'kSecretText',
         'kVehText', 'kModelText', 'kVehCatNames', 'kPostFxText',
         'kOutfitNameText')
MENUS = ('kMain', 'kDebug', 'kPreview', 'kNested', 'kTextures', 'kTeleport',
         'kPlayer', 'kNotify', 'kEsp', 'kWorld', 'kWeatherPage', 'kTime',
         'kMisc', 'kPostFx', 'kWater', 'kVehicle', 'kVehPaint')
CHOICES = ('kQuality', 'kSeats', 'kEspCol', 'kWxWind', 'kWxClouds',
           'kWaterLook', 'kRgbZone', 'kWdSex', 'kPaintFam')

# Tables whose rows hold byte offsets into one of the text blobs.  When a blob
# is rebuilt with translations every such field is remapped by the generator;
# the C code only ever adds these fields to the blob base, so it needs no
# change.  Field indexes refer to the ROWS format tuple.
BLOB_OFFSETS = {
    'kPlaces': ((4, 'kPlaceText'), (7, 'kPlaceText')),
    'kSecrets': ((4, 'kSecretText'), (7, 'kSecretText')),
    'kWdWords': ((2, 'kWdText'),),
    'kWdNames': ((2, 'kWdNameText'),),
    'kOutfitNames': ((2, 'kOutfitNameText'),),
    'kModels': ((0, 'kModelText'),),
    'kPlaceCats': ((0, 'kPlaceText'),),
    'kSecretCats': ((0, 'kSecretText'),),
    'kModelCats': ((0, 'kModelText'),),
    'kVehClass': ((2, 'kVehText'),),
    'kVeh': ((4, 'kVehText'),),
    'kVehCat': ((1, 'kVehCatNames'),),
    'kWdCats': ((2, 'kWdText'),),
    'kPostFxA': ((0, 'kPostFxText'),),
    'kPostFxB': ((0, 'kPostFxText'),),
    'kPostFxC': ((0, 'kPostFxText'),),
    'kWdGroupOff': ((0, 'kWdText'),),
}
# The original menu ships Polish text in its blobs.  tools/translations_en.tsv
# maps whole NUL-terminated strings (blob, original, english); the generator
# rebuilds each blob in place and remaps every offset that indexes it.
TRANSLATIONS = ROOT / 'tools/translations_en.tsv'
POLISH_DIACRITICS = 'ąćęłńóśźżĄĆĘŁŃÓŚŹŻ'
# Tokens that stay Polish even without diacritics; used to prove the
# translation table is complete.
POLISH_WORDS = re.compile(
    r'\((widok|wrak|manekin|syrena|ulotka|boja|groby|walec|rz[eź]źba|posąg|'
    r'skrzyn|książk|telefon|satelita|szkielet|obraz|renifer|sanie|trumna|'
    r'puszka|kwiat|kula|łuk|ławka|chmura|bałwan|dłoń|głowa|dzwon|klatka|'
    r'kratka|instalacja|huśtawka|bagażnik|nark|notes|plakat|znak|łódź|'
    r'proteza|tajemnicze|wymiana|złota|brązow|zwykła|srebrna|żółta|biała|'
    r'ciemno|jasno|niebieska|zielona|czerwona|bordowa|granatowa|fioletowa|'
    r'pomarańczowa|różowa|morska|Mikołaj|duży|mały|wielk|z piasku)'
    r'| - strażnik|młody|starszy|bezpański|Zwierzęta:|bohaterowie|'
    r'Postacie|Przechodnie|Pracownicy|Opuszczone|Salony|Statki|Infrastruktura|'
    r'Cmentarze|Osobliwości|Znalezione|Punkty|Apteki|Osiedla|Ładowarki|'
    r'Straż pożarna|Służby|Policja|Gangi')
CLANG = '/opt/homebrew/opt/llvm@22/bin/clang'
OBJCOPY = '/opt/homebrew/opt/llvm@22/bin/llvm-objcopy'

# ---------------------------------------------------------------------------
# Menu extensions
#
# Rows appended to a menu table at generation time, for features this menu adds
# on top of the original ELF.  They are the only data --verify deliberately
# skips: the original rows are still compared byte-for-byte, the owning page's
# kPages count is bumped by the number of appended rows, and the page table is
# compared with only that count field patched.
#
# Each entry is a ready-to-emit MenuItem initializer (type, page, action, flags,
# arg, label, value, min, max, step, reserved, names, text).
# ---------------------------------------------------------------------------
EXTENSIONS = {
    'kPlayer': [
        # Action row (type 0) -> pad.c run_action() case 30, which raises
        # g_ncReq; the script thread performs the actual toggle.
        '{0, 0, 30, 0, 0, "\\116\\157\\040\\143\\154\\157\\164\\150\\151\\156\\147", 0, 0, 0, 0, 0, 0, 0}',
    ],
    'kPostFx': [
        # VI-Patch visual toggles: src/visual.c writes the eboot code these flip.
        # Section header (type 6), then one type-2 toggle per patch (change() XORs *value).
        '{6, 0, 0, 0, 0, "\\114\\145\\156\\163\\040\\046\\040\\163\\143\\162\\145\\145\\156", 0, 0, 0, 0, 0, 0, 0}',
        '{2, 0, 0, 0, 0, "\\116\\157\\040\\166\\151\\147\\156\\145\\164\\164\\145", (int32_t *)&g_visVignette, 0, 0, 0, 0, 0, 0}',
        '{2, 0, 0, 0, 0, "\\116\\157\\040\\144\\141\\162\\153\\040\\145\\144\\147\\145\\163", (int32_t *)&g_visDarkEdges, 0, 0, 0, 0, 0, 0}',
        '{2, 0, 0, 0, 0, "\\116\\157\\040\\144\\145\\160\\164\\150\\040\\157\\146\\040\\146\\151\\145\\154\\144", (int32_t *)&g_visDof, 0, 0, 0, 0, 0, 0}',
        '{2, 0, 0, 0, 0, "\\116\\157\\040\\154\\145\\156\\163\\040\\146\\154\\141\\162\\145", (int32_t *)&g_visLensFlare, 0, 0, 0, 0, 0, 0}',
    ],
}


def relocation_map(data):
    """address -> target for every R_X86_64_RELATIVE relocation."""
    shoff = struct.unpack_from('<Q', data, 40)[0]
    entsize, count = struct.unpack_from('<HH', data, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * entsize)
                for i in range(count)]
    relocations = {}
    for sec in sections:
        if sec[1] == 4:
            for pos in range(sec[4], sec[4] + sec[5], sec[9]):
                address, info, target = struct.unpack_from('<QQq', data, pos)
                if info == 8:
                    relocations[address] = target
    return relocations


def page_index_of(symbols, relocations, table):
    """Index of the kPages row whose items pointer is the given table."""
    address, size, _ = symbols['kPages']
    target = symbols[table][0]
    for index in range(size // 16):
        if relocations.get(address + index * 16) == target:
            return index
    raise ValueError(f'{table}: not referenced from kPages')


def extension_pages(symbols, relocations):
    """kPages row index -> number of appended rows for its table."""
    return {page_index_of(symbols, relocations, name): len(rows) for name, rows in EXTENSIONS.items()}


class BlobLayout:
    """A rebuilt text blob plus the offset remap every indexing table needs."""

    def __init__(self, name, data, remap, strings):
        self.name = name
        self.data = data            # rebuilt bytes (translations applied)
        self.remap = remap          # original offset -> rebuilt offset
        self.strings = strings      # original offset -> original bytes


def load_translations():
    """blob -> {original string: english string} from tools/translations_en.tsv."""
    translations = {name: {} for name in BLOBS}
    for number, line in enumerate(TRANSLATIONS.read_text().splitlines(), 1):
        if not line or line.startswith('#'):
            continue
        fields = line.split('\t')
        if len(fields) != 3:
            raise ValueError(f'{TRANSLATIONS}:{number}: expected three tab-separated columns')
        blob, original, english = fields
        if blob not in translations:
            raise ValueError(f'{TRANSLATIONS}:{number}: unknown blob {blob}')
        if not original or not english:
            raise ValueError(f'{TRANSLATIONS}:{number}: empty column')
        if original == english:
            raise ValueError(f'{TRANSLATIONS}:{number}: translation is a no-op')
        if original in translations[blob]:
            raise ValueError(f'{TRANSLATIONS}:{number}: duplicate key for {blob}')
        translations[blob][original] = english
    return translations


def blob_layouts(symbols):
    """Rebuild every blob in order, translating whole strings and remapping offsets."""
    translations = load_translations()
    layouts = {}
    used = set()
    for name in BLOBS:
        _, size, raw = symbols[name]
        data = bytearray()
        remap = {}
        strings = {}
        offset = 0
        while offset < size:
            end = raw.index(0, offset)
            text = raw[offset:end]
            key = text.decode('utf-8')
            english = translations[name].get(key)
            if english is not None:
                used.add((name, key))
                text = english.encode('utf-8')
            remap[offset] = len(data)
            strings[offset] = raw[offset:end]
            data += text + b'\x00'
            offset = end + 1
        if offset != size:
            raise ValueError(f'{name}: string walk ended at 0x{offset:x}, not 0x{size:x}')
        layouts[name] = BlobLayout(name, bytes(data), remap, strings)
    unused = [(blob, key) for blob, table in translations.items()
              for key in table if (blob, key) not in used]
    if unused:
        raise ValueError(f'{TRANSLATIONS}: keys not present in their blob: {unused[:5]}')
    return layouts


def translated_rows(name, raw, layouts):
    """Row bytes with every blob offset field remapped to the rebuilt blob."""
    fields = BLOB_OFFSETS.get(name)
    if not fields:
        return raw
    fmt = ROWS[name][1]
    stride = struct.calcsize(fmt)
    out = bytearray(raw)
    for index, row in enumerate(struct.iter_unpack(fmt, raw)):
        values = list(row)
        for field, blob in fields:
            old = values[field]
            if old not in layouts[blob].remap:
                raise ValueError(f'{name}[{index}] field {field}: 0x{old:x} is not a string start in {blob}')
            values[field] = layouts[blob].remap[old]
        struct.pack_into(fmt, out, index * stride, *values)
    return bytes(out)


def elf_tables(data):
    if data[:6] != b'\x7fELF\x02\x01':
        raise ValueError('expected little-endian ELF64')
    shoff = struct.unpack_from('<Q', data, 40)[0]
    entsize, count = struct.unpack_from('<HH', data, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * entsize)
                for i in range(count)]
    symbols = {}
    for section in sections:
        if section[1] != 2:  # SHT_SYMTAB
            continue
        strings = sections[section[6]]
        st = data[strings[4]:strings[4] + strings[5]]
        for pos in range(section[4], section[4] + section[5], section[9]):
            name, info, other, index, addr, size = struct.unpack_from('<IBBHQQ', data, pos)
            if not name or not size or index >= len(sections):
                continue
            end = st.index(0, name)
            label = st[name:end].decode('utf-8')
            sec = sections[index]
            if sec[3] <= addr and addr + size <= sec[3] + sec[5]:
                off = sec[4] + addr - sec[3]
                symbols[label] = (addr, size, data[off:off + size])
    return symbols


def table_strings(data, symbols, name):
    shoff = struct.unpack_from('<Q', data, 40)[0]
    entsize, count = struct.unpack_from('<HH', data, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * entsize)
                for i in range(count)]
    start, size, _ = symbols[name]
    refs = {}
    for sec in sections:
        if sec[1] != 4:
            continue
        for pos in range(sec[4], sec[4] + sec[5], sec[9]):
            address, info, target = struct.unpack_from('<QQq', data, pos)
            if start <= address < start + size:
                if info != 8:
                    raise ValueError('unexpected animation relocation')
                for target_sec in sections:
                    if target_sec[3] <= target < target_sec[3] + target_sec[5] and target_sec[1] != 8:
                        offset = target_sec[4] + target - target_sec[3]
                        end = data.index(0, offset, target_sec[4] + target_sec[5])
                        refs[address] = data[offset:end]
                        break
                else:
                    raise ValueError(f'unmapped animation string {target:x}')
    return refs


def float_literal(value):
    if not math.isfinite(value):
        raise ValueError('non-finite float needs explicit bit-preserving representation')
    return value.hex() + 'f'


def byte_literal(data):
    # Octal escapes always consume exactly three digits and preserve embedded NULs.
    lines = []
    for i in range(0, len(data), 32):
        lines.append('    "' + ''.join('\\%03o' % b for b in data[i:i + 32]) + '"')
    return '\n'.join(lines)


def elf_sections_of(data):
    shoff = struct.unpack_from('<Q', data, 40)[0]
    entsize, count = struct.unpack_from('<HH', data, 58)
    return [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * entsize)
            for i in range(count)]


def original_string(data, address):
    for sec in elf_sections_of(data):
        if sec[1] != 8 and sec[3] <= address < sec[3] + sec[5]:
            offset = sec[4] + address - sec[3]
            return data[offset:data.index(0, offset, sec[4] + sec[5])]
    return None


def generate(symbols, layouts):
    header = ['#ifndef LEONIDA_TABLES_H', '#define LEONIDA_TABLES_H',
              '#include "types.h"', '']
    source = ['/* Generated by tools/gen_tables.py; do not edit. */',
              '#include "tables.h"', '']
    header.extend([
        'typedef struct OutfitNameRow { uint32_t hash, u_04; uint16_t text_offset, u_0a; } OutfitNameRow;',
        '_Static_assert(sizeof(OutfitNameRow) == 12, "outfit name row size");',
        '_Static_assert(offsetof(OutfitNameRow, text_offset) == 8, "outfit name text offset");',
        'typedef struct ModelRow { uint32_t text_offset, label_hash, u_08, u_0c, u_10, u_14; } ModelRow;',
        '_Static_assert(sizeof(ModelRow) == 24, "model row size");',
        '_Static_assert(offsetof(ModelRow, label_hash) == 4, "model label hash");',
        'typedef struct VehicleClassRow { uint16_t first, count; uint32_t text_offset; } VehicleClassRow;',
        '_Static_assert(sizeof(VehicleClassRow) == 8 && offsetof(VehicleClassRow, text_offset) == 4, \"vehicle class layout\");',
        'typedef struct VehicleRow { uint32_t u_00, u_04, hash; uint16_t u_0c, text_offset; } VehicleRow;',
        '_Static_assert(sizeof(VehicleRow) == 16 && offsetof(VehicleRow, text_offset) == 14, \"vehicle layout\");',
        'typedef struct VehicleCategoryRow { uint32_t hash; uint16_t name_offset; uint8_t group, u_07; } VehicleCategoryRow;',
        '_Static_assert(sizeof(VehicleCategoryRow) == 8 && offsetof(VehicleCategoryRow, name_offset) == 4, \"vehicle category layout\");',
        'typedef struct WardrobeCategoryRow { uint32_t text_offset, u_04, u_08, u_0c, u_10; } WardrobeCategoryRow;',
        '_Static_assert(sizeof(WardrobeCategoryRow) == 20, \"wardrobe category layout\");',
        'typedef struct GfxAnimRow { const char *name, *class_name, *url; uint16_t unknown, width, height, padding; float duration, x, y, draw_width, draw_height; uint32_t trailing; } GfxAnimRow;',
        '_Static_assert(sizeof(GfxAnimRow) == 56 && offsetof(GfxAnimRow, x) == 0x24, "animation layout");',
        'typedef struct BlipSpriteRow { uint32_t id, texture, overlay, u_0c; const char *name; } BlipSpriteRow;',
        '_Static_assert(sizeof(BlipSpriteRow) == 24 && offsetof(BlipSpriteRow, name) == 16, "blip sprite layout");',
        'typedef struct WeatherRow { const char *name; uint32_t hash, u_0c; } WeatherRow;',
        '_Static_assert(sizeof(WeatherRow) == 16 && offsetof(WeatherRow, hash) == 8, "weather layout");',
        'typedef struct ItemNamedHash { uint32_t hash, unknown; const char *name; } ItemNamedHash;',
        '_Static_assert(sizeof(ItemNamedHash) == 16 && offsetof(ItemNamedHash, name) == 8, "named hash layout");',
        'typedef struct WaterLookRow { float u_00, u_04, u_08, u_0c, u_10, u_14; } WaterLookRow;',
        '_Static_assert(sizeof(WaterLookRow) == 24, "water look layout");',
        'typedef struct EspRgbRow { uint8_t r, g, b; } EspRgbRow;',
        '_Static_assert(sizeof(EspRgbRow) == 3, "ESP RGB layout");',
        'typedef struct IconTintRow { uint64_t icon_index; double values[8]; } IconTintRow;',
        '_Static_assert(sizeof(IconTintRow) == 72 && offsetof(IconTintRow, values) == 8, "icon tint layout");',
        'typedef struct TintTriple { double r, g, b; } TintTriple;',
        '_Static_assert(sizeof(TintTriple) == 24, "tint triple layout");',
        '',
    ])
    for name, (ctype, fmt) in ROWS.items():
        addr, size, raw = symbols[name]
        stride = struct.calcsize(fmt)
        if size % stride:
            raise ValueError(f'{name}: size {size} is not a multiple of {stride}')
        count = size // stride
        cname = name.replace('.', '_')
        header.append(f'extern const {ctype} {cname}[{count}];')
        source.append(f'const {ctype} {cname}[{count}] __attribute__((section(".table.{name}"), used)) = {{')
        for row in struct.iter_unpack(fmt, translated_rows(name, raw, layouts)):
            values = [(x.hex() if 'd' in fmt else float_literal(x)) if isinstance(x, float)
                      else (str(x) if x < 0 else f'0x{x:08x}u') for x in row]
            scalar = ctype in ('uint16_t', 'uint32_t', 'uint64_t', 'int32_t', 'float', 'double')
            if name == 'icons_style.tint':
                # IconTintRow holds an index followed by an eight-value array.
                text = '{' + values[0] + ', {' + ', '.join(values[1:]) + '}}'
            else:
                text = values[0] if scalar else '{' + ', '.join(values) + '}'
            source.append('    ' + text + ',')
        source.extend(['};', ''])
    for original_name, cname in REL_POINTERS.items():
        addr, size, raw = symbols[original_name]
        header.append(f'extern const char *const {cname}[{size // 4}];')
        source.append(f'const char *const {cname}[{size // 4}] __attribute__((section(".table.{original_name}"), used)) = {{')
        for value in struct.unpack(f'<{size // 4}i', raw):
            text = original_string(ELF.read_bytes(), addr + value)
            if text is None:
                raise ValueError(f'{original_name}: offset {value} does not resolve')
            source.append('    "' + ''.join('\\%03o' % b for b in text) + '",')
        source.extend(['};', ''])
    for name in BLOBS:
        data = layouts[name].data
        header.append(f'extern const char {name}[{len(data)}];')
        source.append(f'const char {name}[{len(data)}] __attribute__((section(".table.{name}"), used)) =')
        source.append(byte_literal(data) + ';')
        source.append('')
    addr, size, raw = symbols['kAnims']
    refs = table_strings(ELF.read_bytes(), symbols, 'kAnims')
    header.append(f'extern const GfxAnimRow kAnims[{size // 56}];')
    source.append(f'const GfxAnimRow kAnims[{size // 56}] __attribute__((section(".table.kAnims"), used)) = {{')
    for index, row in enumerate(struct.iter_unpack('<QQQHHHHfffffI', raw)):
        ptrs = []
        for slot in range(3):
            pos = addr + index * 56 + slot * 8
            if pos in refs:
                ptrs.append('"' + ''.join('\\%03o' % b for b in refs[pos]) + '"')
            else:
                if row[slot]:
                    raise ValueError('unrelocated non-null animation pointer')
                ptrs.append('0')
        values = [float_literal(x) if isinstance(x, float) else f'0x{x:x}u' for x in row[3:]]
        source.append('    {' + ', '.join(ptrs + values) + '},')
    source.extend(['};', ''])
    for name, ctype, fmt, pointer_fields in (
        ('kImgDicts', 'ImageDictRow', '<IIQHHI', {2: 8}),
        ('kImgTex', 'ImageTextureRow', '<IHHQ', {3: 8}),
        ('gta6_blip_sprites', 'BlipSpriteRow', '<IIIIQ', {4: 16}),
        ('kWeather', 'WeatherRow', '<QII', {0: 0}),
        ('kWheelType', 'ItemNamedHash', '<IIQ', {2: 8}),
        ('kVehGroup', 'ItemNamedHash', '<IIQ', {2: 8}),
    ):
        addr, size, raw = symbols[name]
        stride = struct.calcsize(fmt)
        refs = table_strings(ELF.read_bytes(), symbols, name)
        header.append(f'extern const {ctype} {name}[{size // stride}];')
        source.append(f'const {ctype} {name}[{size // stride}] __attribute__((section(".table.{name}"), used)) = {{')
        for index, row in enumerate(struct.iter_unpack(fmt, raw)):
            values = []
            for field, value in enumerate(row):
                if field in pointer_fields:
                    pos = addr + index * stride + pointer_fields[field]
                    if pos in refs:
                        values.append('"' + ''.join('\\%03o' % b for b in refs[pos]) + '"')
                    elif value == 0:
                        values.append('0')
                    else:
                        raise ValueError(f'{name}: unrelocated pointer')
                else:
                    values.append(f'0x{value:x}u')
            source.append('    {' + ', '.join(values) + '},')
        source.extend(['};', ''])
    for original_name, cname in (('get_item.kShade', 'kItemShades'),
                                 ('esp_skel_of.kSkip', 'esp_skel_of_kSkip')):
        addr, size, raw = symbols[original_name]
        refs = table_strings(ELF.read_bytes(), symbols, original_name)
        header.append(f'extern const char *const {cname}[{size // 8}];')
        source.append(f'const char *const {cname}[{size // 8}] __attribute__((section(".table.{original_name}"), used)) = {{')
        for index in range(size // 8):
            value = refs[addr + index * 8]
            source.append('    "' + ''.join('\\%03o' % b for b in value) + '",')
        source.extend(['};', ''])
    addr, size, raw = symbols['kFxLists']
    refs = table_strings(ELF.read_bytes(), symbols, 'kFxLists')
    header.append('extern const EffectList kFxLists[3];')
    source.append('const EffectList kFxLists[3] __attribute__((section(".table.kFxLists"), used)) = {')
    for index, (_, count, _) in enumerate(struct.iter_unpack('<QQQ', raw)):
        name = refs[addr + index * 24 + 16]
        text = '"' + ''.join('\\%03o' % b for b in name) + '"'
        source.append(f'    {{ kPostFx{chr(65 + index)}, {count}u, {text} }},')
    source.extend(['};', ''])
    header.append('extern const MenuPage kPages[45];')
    for name in MENUS:
        rows = symbols[name][1] // 56 + len(EXTENSIONS.get(name, ()))
        header.append(f'extern const MenuItem {name}[{rows}];')
    for name in CHOICES:
        header.append(f'extern const char *const {name}[{symbols[name][1] // 8}];')
    header.extend(['', '#endif', ''])
    return '\n'.join(header), '\n'.join(source)


def generate_menu(symbols):
    data = ELF.read_bytes()
    shoff = struct.unpack_from('<Q', data, 40)[0]
    entsize, count = struct.unpack_from('<HH', data, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * entsize)
                for i in range(count)]
    relocations = relocation_map(data)
    extra_pages = extension_pages(symbols, relocations)
    def literal(target):
        for sec in sections:
            if sec[1] != 8 and sec[3] <= target < sec[3] + sec[5]:
                offset = sec[4] + target - sec[3]
                end = data.index(0, offset, sec[4] + sec[5])
                return '"' + ''.join('\\%03o' % b for b in data[offset:end]) + '"'
        raise ValueError(f'unmapped string {target:x}')
    def target_expr(target, slot):
        if target is None:
            return '0'
        if 0x2f680 <= target < 0xbc000:
            return literal(target)
        for name in CHOICES:
            if symbols[name][0] == target:
                return name
        for name, (address, size, _) in symbols.items():
            if name.startswith('g_') and address <= target < address + size:
                cast = 'int32_t *' if slot == 16 else 'const char *'
                return f'({cast})((char *)&{name} + {target - address})'
        raise ValueError(f'unresolved menu pointer 0x{target:x}')
    out = ['/* Generated by tools/gen_tables.py; do not edit. */',
           '#include \"tables.h\"', '#include \"globals.h\"', '']
    for name in CHOICES:
        address, size, raw = symbols[name]
        out.append(f'const char *const {name}[{size // 8}] __attribute__((section(".table.{name}"), used)) = {{')
        for index in range(size // 8):
            target = relocations.get(address + index * 8)
            out.append('    ' + (literal(target) if target is not None else '0') + ',')
        out.extend(['};', ''])
    for name in MENUS:
        address, size, raw = symbols[name]
        extra = EXTENSIONS.get(name, ())
        out.append(f'const MenuItem {name}[{size // 56 + len(extra)}] __attribute__((section(".table.{name}"), used)) = {{')
        for index, row in enumerate(struct.iter_unpack('<BBBBiQQiiiIQQ', raw)):
            values = [str(v) for v in row]
            for field, offset in ((5, 8), (6, 16), (11, 40), (12, 48)):
                values[field] = target_expr(relocations.get(address + index * 56 + offset), offset)
            out.append('    {' + ', '.join(values) + '},')
        for row in extra:
            out.append('    ' + row + ',')
        out.extend(['};', ''])
    address, size, raw = symbols['kPages']
    out.append('const MenuPage kPages[45] __attribute__((section(".table.kPages"), used)) = {')
    for index, (_, count) in enumerate(struct.iter_unpack('<QQ', raw)):
        target = relocations.get(address + index * 16)
        if target is None:
            ptr = '0'
        else:
            ptr = next((name for name in MENUS if symbols[name][0] == target), None)
            if ptr is None:
                raise ValueError(f'unresolved page pointer 0x{target:x}')
        out.append(f'    {{ {ptr}, {count + extra_pages.get(index, 0)}u }},')
    out.extend(['};', ''])
    return '\n'.join(out)


def generate_notes(symbols, layouts):
    names = [name for name, (address, size, _) in symbols.items()
             if size and (0x1f1d0 <= address < 0x2f670 or 0x2f680 <= address < 0xbc000)]
    names.sort(key=lambda name: symbols[name][0])
    functions = {}
    current = None
    for line in (ROOT / 'raw/LeonidaMenu.ghidra.c').read_text().splitlines():
        match = re.match(r'// ==== (\S+) @ ', line)
        if match:
            current = match.group(1)
        elif current:
            for name in names:
                if re.search(r'(?<![A-Za-z0-9_])' + re.escape(name) + r'(?![A-Za-z0-9_])', line):
                    functions.setdefault(name, set()).add(current)
    meanings = {
        'PlaceRow': 'x, y, z, heading: floats; text_offset: text-blob byte offset; label_hash and secondary_label_hash: hashes; unknown: unidentified.',
        'WordRow': 'hash: identifier hash; unknown: unidentified 32-bit value; text_offset: text-blob byte offset.',
        'EffectRow': 'text_offset: effect-name byte offset; hash: effect hash.',
        'OutfitNameRow': 'hash: identifier hash; u_04: unidentified; text_offset: text-blob byte offset; u_0a: unidentified.',
        'ModelRow': 'text_offset: model-name byte offset; label_hash: label hash; u_08 through u_14: unidentified.',
        'uint16_t': 'Icon width in pixels.',
        'uint32_t': '32-bit hash, offset, or identifier; interpretation depends on table.',
        'uint64_t': '64-bit value; interpretation depends on table.',
        'CategoryRow': 'text_offset: byte offset; first and count: row range; label_hash: label hash.',
        'VehicleClassRow': 'first and count: vehicle range; text_offset: text-blob byte offset.',
        'VehicleRow': 'hash: model hash; text_offset: text-blob byte offset; other fields unidentified.',
        'VehicleCategoryRow': 'hash: category hash; name_offset: text-blob byte offset; group: group index; u_07 unidentified.',
        'WardrobeCategoryRow': 'text_offset: text-blob byte offset; remaining fields unidentified.',
        'int32_t': 'Signed offset relative to this table.',
        'float': 'Single-precision table value.',
        'double': 'Double-precision tint component.',
        'IconTintRow': 'Icon index in the low byte followed by eight double-precision values.',
        'TintTriple': 'Red, green and blue double-precision tint components.',
        'WaterLookRow': 'Six single-precision water appearance parameters.',
        'EspRgbRow': 'Red, green and blue byte components.',
    }
    pointer_rows = {
        'kAnims': ('GfxAnimRow', 56, 'String pointers, dimensions, duration and drawing coordinates.'),
        'kImgDicts': ('ImageDictRow', 24, 'Two hashes, name pointer, first/count and reserved value.'),
        'kImgTex': ('ImageTextureRow', 16, 'Hash, width, height and name pointer.'),
        'gta6_blip_sprites': ('BlipSpriteRow', 24, 'Identifier, texture, overlay, reserved value and name pointer.'),
        'kWeather': ('WeatherRow', 16, 'Name pointer, weather hash and reserved value.'),
        'kFxLists': ('EffectList', 24, 'Effect rows pointer, row count and name pointer.'),
        'kWheelType': ('ItemNamedHash', 16, 'Hash, unidentified 32-bit value and name pointer.'),
        'kVehGroup': ('ItemNamedHash', 16, 'Hash, unidentified 32-bit value and name pointer.'),
        'kPages': ('MenuPage', 16, 'MenuItem pointer and row count.'),
        'kIconUrl.rel': ('const char *', 8, 'Icon URL string pointer; the original table-relative offset is emitted as an absolute pointer.'),
        'icons_style.mul.rel': ('const char *', 8, 'ColorTransform member-name pointer; emitted as an absolute pointer.'),
        'pm_init.url.rel': ('const char *', 8, 'Marker URL string pointer; emitted as an absolute pointer.'),
        'get_item.kShade': ('const char *', 8, 'Shade-name pointer; exported as kItemShades.'),
        'esp_skel_of.kSkip': ('const char *', 8, 'Skeleton-name exclusion substring pointers; exported as esp_skel_of_kSkip.'),
    }
    pointer_rows.update({name: ('MenuItem', 56, 'Type, page, action, flags, argument, label and value pointers, bounds, step, choices and text pointer.') for name in MENUS})
    pointer_rows.update({name: ('const char *', 8, 'Choice-label pointer.') for name in CHOICES})
    lines = ['# Constant table inventory', '',
             'Function-local ELF symbols are exported with dots replaced by underscores (except get_item.kShade, exported as kItemShades). Relative offset tables (kIconUrl.rel, icons_style.mul.rel, pm_init.url.rel) are exported as pointer tables resolved at link time, because their original values are offsets from the table address in the original image layout.', '']
    for name in names:
        addr, size, raw = symbols[name]
        if name in ROWS:
            ctype, fmt = ROWS[name]
            count = size // struct.calcsize(fmt)
            fields = meanings[ctype]
        elif name in BLOBS:
            ctype, count = 'char', size
            fields = 'NUL-separated byte strings; offsets refer to bytes within this blob.'
        elif name in pointer_rows:
            ctype, stride, fields = pointer_rows[name]
            count = size // stride
        else:
            ctype, count = 'unrecovered', 'unknown'
            fields = 'Not yet decoded or emitted.'
        users = ', '.join(sorted(functions.get(name, ()))) or 'No direct named reference in Ghidra output'
        exported = 'kItemShades' if name == 'get_item.kShade' else name.replace('.', '_')
        if '.' in name and not users.startswith(name.split('.')[0]):
            users = name.split('.')[0] + '; ' + users
        lines.extend([f'## {name}', '',
                      f'- Address: `0x{addr:x}`; size: `0x{size:x}`; export: `{exported}`; type: `{ctype}`; count: {count}.',
                      f'- Fields: {fields}',
                      f'- Named references: {users}.', ''])
    translations = load_translations()
    if any(translations.values()):
        lines.extend(['## Translations', '',
                      'The original menu ships Polish text. `tools/translations_en.tsv` maps whole '
                      'NUL-terminated blob strings to English; every table that indexes a blob has its '
                      'offset fields remapped to the rebuilt blob, keeping the original blob ordering. '
                      '`--verify` compares unchanged strings byte for byte and checks that every remapped '
                      'offset resolves to the translation of the string it originally addressed.', ''])
        for name in BLOBS:
            layout = layouts[name]
            lines.append(f'- `{name}`: {len(translations[name])} string(s) translated; '
                         f'size 0x{symbols[name][1]:x} -> 0x{len(layout.data):x}.')
        tables = ', '.join(f'`{name}`' for name in BLOB_OFFSETS)
        lines.extend(['', f'Offset tables regenerated: {tables}.', ''])
    if EXTENSIONS:
        lines.extend(['## Menu extensions', '',
                      'Rows appended by tools/gen_tables.py; they are not present in the original ELF and '
                      '--verify skips exactly these slots.', ''])
        for name, rows in EXTENSIONS.items():
            lines.append(f'- `{name}`: {len(rows)} appended row(s); the owning kPages entry count grows to match.')
        lines.append('')
    return '\n'.join(lines)


def elf_sections(data):
    offset = struct.unpack_from('<Q', data, 40)[0]
    size, count, names_index = struct.unpack_from('<HHH', data, 58)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, offset + i * size)
                for i in range(count)]
    names_section = sections[names_index]
    names = data[names_section[4]:names_section[4] + names_section[5]]
    def name_at(offset):
        return names[offset:names.index(0, offset)].decode()
    return sections, [name_at(sec[0]) for sec in sections]


def check_relocations(original, object_data, symbols, table_names):
    original_sections, _ = elf_sections(original)
    original_relocs = {}
    for sec in original_sections:
        if sec[1] == 4:
            for pos in range(sec[4], sec[4] + sec[5], sec[9]):
                address, info, target = struct.unpack_from('<QQq', original, pos)
                if info == 8:
                    original_relocs[address] = target
    sections, section_names = elf_sections(object_data)
    def original_string(address):
        for sec in original_sections:
            if sec[1] != 8 and sec[3] <= address < sec[3] + sec[5]:
                off = sec[4] + address - sec[3]
                return original[off:original.index(0, off, sec[4] + sec[5])]
        return None
    errors = []
    for name in table_names:
        section_name = '.table.' + name
        if section_name not in section_names:
            errors.append(f'{name}: missing object section')
            continue
        section_index = section_names.index(section_name)
        address, size, _ = symbols[name]
        expected = {pos - address: target for pos, target in original_relocs.items()
                    if address <= pos < address + size}
        actual = {}
        for sec in sections:
            if sec[1] != 4 or sec[7] != section_index:
                continue
            symsec = sections[sec[6]]
            strsec = sections[symsec[6]]
            strings = object_data[strsec[4]:strsec[4] + strsec[5]]
            for pos in range(sec[4], sec[4] + sec[5], sec[9]):
                offset, info, addend = struct.unpack_from('<QQq', object_data, pos)
                symbol_index, kind = info >> 32, info & 0xffffffff
                if kind != 1:
                    errors.append(f'{name}+{offset:x}: unexpected relocation type {kind}')
                    continue
                sympos = symsec[4] + symbol_index * symsec[9]
                name_offset, _, _, index, value, _ = struct.unpack_from('<IBBHQQ', object_data, sympos)
                symname = strings[name_offset:strings.index(0, name_offset)].decode()
                if symname in symbols:
                    actual[offset] = ('address', symbols[symname][0] + addend)
                elif index and index < len(sections) and sections[index][1] != 8:
                    target_sec = sections[index]
                    start = target_sec[4] + value + addend
                    end = object_data.index(0, start, target_sec[4] + target_sec[5])
                    actual[offset] = ('string', object_data[start:end])
                else:
                    actual[offset] = ('unresolved', symname)
        if name in EXTENSIONS:
            # Appended rows may add their own relocations; only the original rows are compared.
            actual = {offset: value for offset, value in actual.items() if offset < symbols[name][1]}
        if actual.keys() != expected.keys():
            errors.append(f'{name}: relocation slots differ')
        for offset in actual.keys() & expected.keys():
            kind, value = actual[offset]
            wanted = expected[offset] if kind == 'address' else original_string(expected[offset])
            if value != wanted:
                errors.append(f'{name}+{offset:x}: relocation target differs')
    return errors


def check_rel_pointer_strings(original, object_data, symbols):
    """Every entry of a relative-offset table must resolve to its original string."""
    sections, section_names = elf_sections(object_data)
    errors = []
    for original_name, cname in REL_POINTERS.items():
        section_name = '.table.' + original_name
        if section_name not in section_names:
            errors.append(f'{original_name}: missing object section')
            continue
        section_index = section_names.index(section_name)
        base, size, raw = symbols[original_name]
        expected = [original_string(original, base + value)
                    for value in struct.unpack(f'<{size // 4}i', raw)]
        actual = {}
        for sec in sections:
            if sec[1] != 4 or sec[7] != section_index:
                continue
            symsec = sections[sec[6]]
            strings = object_data[sections[symsec[6]][4]:sections[symsec[6]][4] + sections[symsec[6]][5]]
            for pos in range(sec[4], sec[4] + sec[5], sec[9]):
                offset, info, addend = struct.unpack_from('<QQq', object_data, pos)
                symbol_index, kind = info >> 32, info & 0xffffffff
                if kind != 1:
                    errors.append(f'{original_name}+{offset:x}: relocation type {kind}')
                    continue
                sympos = symsec[4] + symbol_index * symsec[9]
                name_offset, _, _, index, value, _ = struct.unpack_from('<IBBHQQ', object_data, sympos)
                symname = strings[name_offset:strings.index(0, name_offset)].decode()
                if symname in symbols:
                    target = symbols[symname][0] + addend
                elif index < len(sections) and sections[index][1] != 8:
                    target_sec = sections[index]
                    start = target_sec[4] + value + addend
                    end = object_data.index(0, start, target_sec[4] + target_sec[5])
                    actual[offset] = ('string', object_data[start:end])
                    continue
                else:
                    actual[offset] = ('unresolved', symname)
                    continue
                actual[offset] = ('string', original_string(original, target))
        for index, wanted in enumerate(expected):
            offset = index * 8
            kind_value = actual.get(offset)
            if kind_value is None or kind_value[0] != 'string' or kind_value[1] != wanted:
                errors.append(f'{original_name}[{index}]: pointer target differs')
    return errors


def compare_menu_table(name, actual, symbols, relocations):
    """Byte comparison of a compiled menu table, skipping exactly the declared EXTENSIONS slots."""
    errors = []
    original = symbols[name][2]
    if name in EXTENSIONS:
        rows = 56 * len(EXTENSIONS[name])
        if actual[:len(original)] != original:
            errors.append(f'{name}: original rows differ')
        if len(actual) != len(original) + rows:
            errors.append(f'{name}: extension row count differs')
        return errors
    if name == 'kPages':
        expected = bytearray(original)
        for index, extra in extension_pages(symbols, relocations).items():
            count = struct.unpack_from('<Q', original, index * 16 + 8)[0]
            struct.pack_into('<Q', expected, index * 16 + 8, count + extra)
        if actual != bytes(expected):
            errors.append('kPages: bytes differ outside the declared page counts')
        return errors
    if actual != original:
        errors.append(f'{name}: object bytes differ')
    return errors


def check_blob_rebuild(symbols, layouts):
    """The rebuilt blob must be the original string sequence with exactly the declared swaps."""
    errors = []
    translations = load_translations()
    for name in BLOBS:
        _, size, raw = symbols[name]
        pieces = []
        offset = 0
        while offset < size:
            end = raw.index(0, offset)
            key = raw[offset:end].decode('utf-8')
            pieces.append(translations[name].get(key, key).encode('utf-8'))
            offset = end + 1
        if b'\x00'.join(pieces) + b'\x00' != layouts[name].data:
            errors.append(f'{name}: rebuilt blob is not the original sequence with the declared translations')
        if not translations[name]:
            if any(layouts[name].remap[offset] != offset for offset in layouts[name].remap):
                errors.append(f'{name}: offsets moved without translations')
    return errors


def check_translation_offsets(symbols, layouts, emitted):
    """Every remapped offset must address the translation of the original string."""
    errors = []
    checked = 0
    translations = load_translations()
    for name, fields in BLOB_OFFSETS.items():
        fmt = ROWS[name][1]
        stride = struct.calcsize(fmt)
        raw = symbols[name][2]
        section = emitted[name]
        for index, row in enumerate(struct.iter_unpack(fmt, raw)):
            emitted_row = struct.unpack_from(fmt, section, index * stride)
            for field, blob in fields:
                old = row[field]
                new = emitted_row[field]
                layout = layouts[blob]
                if new != layout.remap[old]:
                    errors.append(f'{name}[{index}] field {field}: offset 0x{old:x} was not remapped')
                    continue
                key = layout.strings[old].decode('utf-8')
                expected = translations[blob].get(key, key).encode('utf-8')
                end = layout.data.index(0, new)
                checked += 1
                if layout.data[new:end] != expected:
                    errors.append(f'{name}[{index}] field {field}: remapped offset does not resolve to the translated string')
    return errors, checked


def scan_polish(layouts):
    """Remaining Polish text in the generated blobs (diacritics or Polish-only words)."""
    hits = []
    for name, layout in layouts.items():
        for text in layout.data.split(b'\x00'):
            if not text:
                continue
            decoded = text.decode('utf-8')
            if any(ch in POLISH_DIACRITICS for ch in decoded) or POLISH_WORDS.search(decoded):
                hits.append((name, decoded))
    return hits


def verify(symbols, layouts):
    errors = []
    pointers = ('kAnims', 'kImgDicts', 'kImgTex', 'gta6_blip_sprites', 'kWeather',
                'kWheelType', 'kVehGroup', 'get_item.kShade', 'esp_skel_of.kSkip', 'kFxLists')
    covered = (set(ROWS) | set(REL_POINTERS) | set(BLOBS) | set(MENUS) | set(CHOICES) |
               set(pointers) | {'kPages'})
    inventory = {name for name, (address, size, _) in symbols.items()
                 if size and (0x1f1d0 <= address < 0x2f670 or 0x2f680 <= address < 0xbc000)}
    errors.extend(f'{name}: missing table' for name in sorted(inventory - covered))
    for name, (_, fmt) in ROWS.items():
        raw = symbols[name][2]
        encoded = b''.join(struct.pack(fmt, *row) for row in struct.iter_unpack(fmt, raw))
        if encoded != raw:
            errors.append(f'{name}: decoded values do not re-encode')
    relocations = relocation_map(ELF.read_bytes())
    with tempfile.TemporaryDirectory() as tmp:
        obj = Path(tmp) / 'tables.o'
        subprocess.run([CLANG, '-target', 'x86_64-pc-freebsd12-elf', '-ffreestanding',
                        '-fno-builtin', '-std=gnu17', '-fPIC', '-O2', '-c',
                        '-I', str(SRC), str(SRC / 'tables/decoded.c'), '-o', str(obj)], check=True)
        subprocess.run([CLANG, '-target', 'x86_64-pc-freebsd12-elf', '-ffreestanding',
                        '-fno-builtin', '-std=gnu17', '-fPIC', '-O2', '-c',
                        '-I', str(SRC), str(SRC / 'tables/menu_pages.c'),
                        '-o', str(Path(tmp) / 'menu_pages.o')], check=True)
        emitted = {}
        for name in (*ROWS, *BLOBS, 'kAnims', 'kImgDicts', 'kImgTex',
                     'gta6_blip_sprites', 'kWeather', 'kWheelType', 'kVehGroup',
                     'get_item.kShade', 'esp_skel_of.kSkip', 'kFxLists'):
            out = Path(tmp) / name
            subprocess.run([OBJCOPY, '--dump-section', f'.table.{name}={out}', str(obj)], check=True)
            emitted[name] = out.read_bytes()
            if name in BLOBS:
                expected = layouts[name].data
            else:
                expected = translated_rows(name, symbols[name][2], layouts)
            if emitted[name] != expected:
                errors.append(f'{name}: object bytes differ')
        errors.extend(check_blob_rebuild(symbols, layouts))
        offset_errors, checked = check_translation_offsets(symbols, layouts, emitted)
        errors.extend(offset_errors)
        print(f'translation identity: {checked} blob offset(s) checked')
        for name in (*MENUS, *CHOICES, 'kPages'):
            out = Path(tmp) / name
            subprocess.run([OBJCOPY, '--dump-section', f'.table.{name}={out}', str(Path(tmp) / 'menu_pages.o')], check=True)
            errors.extend(compare_menu_table(name, out.read_bytes(), symbols, relocations))
        errors.extend(check_relocations(ELF.read_bytes(), obj.read_bytes(), symbols,
                                       ('kAnims', 'kImgDicts', 'kImgTex', 'gta6_blip_sprites',
                                        'kWeather', 'kWheelType', 'kVehGroup', 'get_item.kShade', 'esp_skel_of.kSkip', 'kFxLists')))
        errors.extend(check_relocations(ELF.read_bytes(), (Path(tmp) / 'menu_pages.o').read_bytes(),
                                       symbols, (*MENUS, *CHOICES, 'kPages')))
        errors.extend(check_rel_pointer_strings(ELF.read_bytes(), obj.read_bytes(), symbols))
    translations = load_translations()
    counts = ', '.join(f'{name} {len(translations[name])}' for name in BLOBS if translations[name]) or 'none'
    print(f'translations: {counts}; {sum(len(v) for v in translations.values())} string(s) total')
    leftovers = scan_polish(layouts)
    if leftovers:
        errors.extend(f'{name}: Polish text remains: {text!r}' for name, text in leftovers)
    print(f'Polish scan: {len(leftovers)} remaining string(s)')
    print(f'{len(errors)} byte or relocation mismatches in {len(covered)} tables')
    for error in errors:
        print(error)
    return not errors


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--verify', action='store_true')
    args = parser.parse_args()
    symbols = elf_tables(ELF.read_bytes())
    layouts = blob_layouts(symbols)
    header, source = generate(symbols, layouts)
    (SRC / 'tables').mkdir(parents=True, exist_ok=True)
    (SRC / 'tables.h').write_text(header)
    (SRC / 'tables/decoded.c').write_text(source)
    (SRC / 'tables/menu_pages.c').write_text(generate_menu(symbols))
    NOTES.parent.mkdir(parents=True, exist_ok=True)
    NOTES.write_text(generate_notes(symbols, layouts))
    if args.verify and not verify(symbols, layouts):
        raise SystemExit(1)


if __name__ == '__main__':
    main()
