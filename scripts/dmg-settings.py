# dmgbuild settings for the AirBeam disk image window.
#
# scripts/release.sh passes the paths:
#   -D app=<path to AirBeam.app> -D background=<path to background.tiff>
# The layout matches scripts/dmg-background.swift: a 640x400 point window,
# 128 point icons centred at (170, 180) and (470, 180) from the top-left.
import os.path

app = defines["app"]  # noqa: F821, dmgbuild provides `defines`
app_name = os.path.basename(app)

format = "UDZO"
files = [app]
symlinks = {"Applications": "/Applications"}
hide_extensions = [app_name]

background = defines["background"]  # noqa: F821
window_rect = ((200, 120), (640, 400))
default_view = "icon-view"
show_status_bar = False
show_tab_view = False
show_toolbar = False
show_pathbar = False
show_sidebar = False

icon_size = 128
text_size = 13
icon_locations = {
    app_name: (170, 180),
    "Applications": (470, 180),
}
