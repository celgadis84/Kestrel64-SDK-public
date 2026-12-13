# mkdocs hook (mkdocs.yml): pages are read as UTF-8, and any byte that is not valid UTF-8 (a
# few docs carry stray Windows-1252 characters; files keep their encoding) is read as
# Windows-1252 instead of failing the build.
import codecs


def _cp1252(err):
    bad = err.object[err.start:err.end]
    return bad.decode('cp1252', errors='replace'), err.end


codecs.register_error('k64_cp1252', _cp1252)


def on_page_read_source(page, config, **kwargs):
    with open(page.file.abs_src_path, 'rb') as f:
        raw = f.read()
    if raw.startswith(codecs.BOM_UTF8):
        raw = raw[3:]
    return raw.decode('utf-8', errors='k64_cp1252')
