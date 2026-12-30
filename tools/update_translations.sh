#!/bin/sh
# Collects the texts of Verdad and brings the files in data/lang up to date.
# See doc/translating-verdad.md. Needs GNU gettext.
#
#   tools/update_translations.sh        update all languages
#   tools/update_translations.sh fr     also start one for French
set -e
cd "$(dirname "$0")/.."

texts=$(mktemp)
trap 'rm -f "$texts"' EXIT

find src -name '*.cpp' -o -name '*.h' | LC_ALL=C sort |
    xgettext --files-from=- --output="$texts" --c++ --from-code=UTF-8 \
        --keyword --keyword=tr:1 --keyword=trLater:1 --keyword=trc:1c,2 --keyword=trcLater:1c,2 \
        --keyword=trn:1,2 --add-location=file --add-comments=Translators: \
        --package-name=Verdad

if [ -n "$1" ] && [ ! -e "data/lang/$1.po" ]; then
    msginit --no-translator --no-wrap --locale="$1" --input="$texts" \
        --output-file="data/lang/$1.po"
fi

for file in data/lang/*.po; do
    echo "$file"
    # Texts that are gone from the source are taken out of the file too.
    msgmerge --quiet --update --backup=none --previous --no-wrap \
        --add-location=file "$file" "$texts"
    msgattrib --no-obsolete --no-wrap --output-file="$file" "$file"
    msgfmt --check --statistics --output-file=/dev/null "$file"
done
