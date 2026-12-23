"""Fills a Partner Center listing export with Shapeword's Store listing.

    python packaging/store/make_listing_import.py <exported.csv>

Partner Center: app overview > Store listings > Export listings gives the
.csv; this fills in its language columns from listings.json beside this file
and makes build/store/listing-import/Shapeword, a folder with the .csv and
the screenshots in Screenshots/. Import that folder with Import listings >
Import folder.

Rows other than ours are left as they came, so the IDs and anything not ours
stay Partner Center's. (The same as File Size's tools/store/Make-ListingImport.py.)
"""
import csv, json, os, shutil, sys

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, '..', '..'))
FOLDER = 'Shapeword'
SHOTS = ['viewer.png', 'still_life.png', 'forest.png', 'sign.png', 'street.png', 'pile.png']


def main(exported):
    listings = json.load(open(os.path.join(HERE, 'listings.json'), encoding='utf-8'))
    with open(exported, encoding='utf-8-sig', newline='') as f:
        rows = list(csv.reader(f))
    header = rows[0]
    languages = [l for l in header[4:] if l]
    missing = [l for l in languages if l not in listings]
    if missing:
        sys.exit('no listing for: ' + ', '.join(missing))

    out = os.path.join(ROOT, 'build', 'store', 'listing-import', FOLDER)
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)

    values = {}
    for lang in languages:
        l = listings[lang]
        v = {
            'Title': 'Shapeword',
            'Description': '\n\n'.join(l['description']),
            'ShortDescription': l['short'],
            'ReleaseNotes': '',
            'CopyrightTrademarkInformation': l['copyright'],
            'AdditionalLicenseTerms': l['license_terms'],
            'DevStudio': l['developed_by'],
        }
        for i, feature in enumerate(l['features'], 1):
            v[f'Feature{i}'] = feature
        for i, term in enumerate(l['keywords'], 1):
            v[f'SearchTerm{i}'] = term
        for i, (shot, caption) in enumerate(zip(SHOTS, l['captions']), 1):
            target = os.path.join(out, lang, shot)
            os.makedirs(os.path.dirname(target), exist_ok=True)
            shutil.copyfile(os.path.join(HERE, 'Screenshots', shot), target)
            v[f'DesktopScreenshot{i}'] = f'{FOLDER}/{lang}/{shot}'
            v[f'DesktopScreenshotCaption{i}'] = caption
        values[lang] = v

    filled = set()
    for row in rows[1:]:
        for col, lang in enumerate(header[4:], 4):
            if row and lang in values and row[0] in values[lang]:
                while len(row) <= col:
                    row.append('')
                row[col] = values[lang][row[0]]
                filled.add(row[0])

    target = os.path.join(out, 'listings.csv')
    with open(target, 'w', encoding='utf-8-sig', newline='') as f:
        csv.writer(f, lineterminator='\r\n').writerows(rows)

    unused = sorted({k for v in values.values() for k in v} - filled)
    print(f'{target}\n{len(languages)} language(s)'
          + (f'; not in the export, so left out: {", ".join(unused)}' if unused else ''))


if __name__ == '__main__':
    main(sys.argv[1])
