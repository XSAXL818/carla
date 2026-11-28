"""Render just the vehicle stills, with the same camera the spin frames use.

This used to be a second, independent renderer, and it drifted from the turntable
one: it kept its own fixed camera offset and its own exposure block, and both
were wrong (see Docs/BUGS-PENDING.md, B9). Two renderers also meant the still and
the spin frames could disagree about framing - and the still, the image the card
shows at rest, was the one captured before auto-exposure had settled.

It is now a thin wrapper over render_vehicle_turntable.py, so there is exactly
one camera fit, one exposure warm-up and one output contract: frames are written
to backend/data/vehicle_art_raw/, and postprocess_vehicle_art.py turns them into
the served images. Rendering a single frame yields the same pose as spin frame
00, which is what the card's still has always been.

    python tools/render_vehicle_thumbs.py --host 127.0.0.1 --port 2000

Then, always:

    python tools/postprocess_vehicle_art.py
"""
from __future__ import annotations

import sys

import render_vehicle_turntable as turntable


def main(argv=None) -> int:
    argv = list(sys.argv[1:] if argv is None else argv)
    # --stills-only keeps this from clobbering the 16-frame spin set, which a
    # single-frame run could not regenerate
    return turntable.main(["--frames", "1", "--stills-only"] + argv)


if __name__ == "__main__":
    raise SystemExit(main())
