#!/bin/sh
# The pictures of the GitHub page (docs/*.png): the co-op test on the hidden
# desktop with [test] shots=1 - the host saves the first panorama (widescreen),
# the pause menu and the co-op page (docs/cover.png is the game's box, from Wikipedia). The co-op page shows
# this PC's real address, so it is blurred in the picture.
# Run it through the short junction (C:\Users\Msi\Tools\dracula\ddraw\test\shots.sh):
# the game's paths must stay under 128 characters.
cd "$(dirname "$0")"
SHOTS=1 ./run_test.sh 0 2
mkdir -p ../../docs
python -I - <<'PY' || { echo 'pictures missing: run/ kept, see run/host/ddraw.log'; exit 1; }
from PIL import Image, ImageFilter
for n in ('pause', 'panorama', 'coop'):
    im = Image.open('run/host/shot_%s.bmp' % n).convert('RGB')
    if n == 'coop':
        box = (305, 151, 548, 174)   # the "Your address" field
        im.paste(im.crop(box).filter(ImageFilter.GaussianBlur(6)), box)
    im.save('../../docs/%s.png' % n, optimize=True)
    print('docs/%s.png' % n)
PY
grep -a "saved shot\|RESULT" run/host/ddraw.log
rm -rf run ddraw_test.dll hidden_run.exe
