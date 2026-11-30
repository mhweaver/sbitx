#!/usr/bin/env python3
"""Pan and zoom the high-definition panadapter with simulated mouse input.

That panadapter has no "span" or "centre" setting to type: the view is moved the way a
user moves it, with the mouse on the waterfall (src/sbitx_gtk.c, do_waterfall and the
scroll handler):

    double-click      zoom in 2x and bring the clicked frequency to the centre
    wheel up / down   zoom 1.25x in / out around the pointer
    drag              pan

So a view is reached as: double-click on the wanted centre frequency, more double-clicks
and wheel steps on the centre for the zoom, then a small drag to put the centre exactly
where it was asked for. This module mirrors the app's own arithmetic
(src/panadapter_view.c) to know where each step leaves the view.

    sim/view.py CENTRE_OFFSET_HZ DOUBLE_CLICKS [WHEEL_STEPS]

CENTRE_OFFSET_HZ is relative to the dial. Span = 25000 / (2^DOUBLE_CLICKS * 1.25^WHEEL_STEPS);
WHEEL_STEPS may be negative. The view must be at its default (full, centred) to begin with.
"""
import subprocess
import sys
import time

FULL_SPAN_HZ = 25000          # PANADAPTER_FULL_SPAN_HZ
MAX_ZOOM = 500.0              # PANADAPTER_VIEW_MAX_ZOOM
FIELD_X, FIELD_W = 360, 915   # the waterfall field at 1280x720, ui_scale 1.0, SPECT NORM
PARK = (660, 60)              # empty screen: where the pointer waits between actions


def xdo(*args):
    subprocess.run(["xdotool", *[str(a) for a in args]], check=True)


class View:
    """panadapter_view.c, with the mouse actions that drive it."""

    def __init__(self, y=420):
        self.zoom, self.center, self.y = 1.0, 0.0, y

    def _clamp(self):
        self.zoom = min(max(self.zoom, 1.0), MAX_ZOOM)
        limit = 0.5 - 0.5 / self.zoom
        self.center = min(max(self.center, -limit), limit)

    def _zoom_at(self, factor, position):
        old = self.zoom
        self.zoom *= factor
        self._clamp()
        self.center += (position - 0.5) * (1.0 / old - 1.0 / self.zoom)
        self._clamp()

    def _pan(self, visible_fraction):
        self.center += visible_fraction / self.zoom
        self._clamp()

    @property
    def span_hz(self):
        return FULL_SPAN_HZ / self.zoom

    @property
    def center_hz(self):
        return self.center * FULL_SPAN_HZ

    def x_of(self, offset_hz):
        """Screen x of a frequency (Hz from the dial) in the current view."""
        p = 0.5 + (offset_hz / FULL_SPAN_HZ - self.center) * self.zoom
        return FIELD_X + p * FIELD_W

    def double_click(self, x):
        x = int(round(min(max(x, FIELD_X + 2), FIELD_X + FIELD_W - 3)))
        xdo("mousemove", x, self.y, "click", "--repeat", 2, "--delay", 80, 1)
        p = (x - FIELD_X) / FIELD_W
        self._zoom_at(2.0, p)
        self._pan(p - 0.5)
        time.sleep(0.9)

    def wheel(self, steps, x=None):
        x = int(round(FIELD_X + FIELD_W / 2 if x is None else x))
        p = (x - FIELD_X) / FIELD_W
        for _ in range(abs(steps)):
            xdo("mousemove", x, self.y, "click", 4 if steps > 0 else 5)
            self._zoom_at(1.25 if steps > 0 else 0.8, p)
            time.sleep(0.4)

    def drag(self, dx):
        """Drag the waterfall dx pixels (positive = to the right = towards lower frequencies)."""
        dx = int(round(dx))
        while dx:
            step = max(-800, min(800, dx))
            x0 = FIELD_X + 50 if step > 0 else FIELD_X + FIELD_W - 50
            xdo("mousemove", x0, self.y)
            time.sleep(0.6)                      # not a double-click with whatever came before
            xdo("mousedown", 1)
            time.sleep(0.15)
            moved = 0
            while moved != step:                 # several motion events, as a hand would make
                inc = max(-40, min(40, step - moved))
                moved += inc
                xdo("mousemove", x0 + moved, self.y)
                time.sleep(0.03)
            time.sleep(0.15)
            xdo("mouseup", 1)
            self._pan(-step / FIELD_W)
            dx -= step
            time.sleep(0.4)

    def go(self, center_offset_hz, double_clicks, wheel_steps=0):
        """From the default view, zoom by 2^double_clicks * 1.25^wheel_steps and centre on
        dial + center_offset_hz. Returns (centre offset, span) actually reached, in Hz."""
        for n in range(double_clicks):
            self.double_click(self.x_of(center_offset_hz) if n == 0 else FIELD_X + FIELD_W / 2)
        self.wheel(wheel_steps)
        # 1 px of drag moves the centre by span/FIELD_W; finish within half a pixel
        self.drag((self.center_hz - center_offset_hz) / self.span_hz * FIELD_W)
        xdo("mousemove", *PARK)
        return self.center_hz, self.span_hz


if __name__ == "__main__":
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    centre, span = View().go(float(sys.argv[1]), int(sys.argv[2]), int(sys.argv[3]) if len(sys.argv) > 3 else 0)
    print(f"view centred {centre:+.1f} Hz from the dial, span {span:.1f} Hz")
