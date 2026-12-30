# Copyright (C) 2026 aKpobzwviq
# SPDX-License-Identifier: GPL-3.0-only
"""Exercise Yelp's URI resolution and Mallard renderer in the installed sandbox."""

import ctypes as c
import sys

import gi

gi.require_version("Gtk", "4.0")
from gi.repository import GLib, Gtk

Gtk.init()
yelp = c.CDLL("libyelp-1.so.0")
ptr = c.c_void_p
string = c.c_char_p


def bind(name, result, *args):
    function = getattr(yelp, name)
    function.argtypes = args
    function.restype = result
    return function


# The platform ships libyelp without a Python introspection typelib.
callback = c.CFUNCTYPE(None, ptr, c.c_int, ptr, ptr)
new_uri = bind("yelp_uri_new", ptr, string)
resolve = bind("yelp_uri_resolve_sync", None, ptr)
get_document = bind("yelp_document_get_for_uri", ptr, ptr)
request = bind("yelp_document_request_page", c.c_int, ptr, string, ptr, callback, ptr, ptr)
read = bind("yelp_document_read_contents", ptr, ptr, string)
finish = bind("yelp_document_finish_read", None, ptr, ptr)

uri = new_uri(b"help:io.github.nuvashalauncher.nuvashalauncher/index")
resolve(uri)
document = get_document(uri)
if not document:
    sys.exit("Yelp could not resolve Nuvasha Help")

loop = GLib.MainLoop()
rendered = b""


@callback
def ready(doc, signal, data, error):
    global rendered
    if signal == 1:  # YELP_DOCUMENT_SIGNAL_INFO precedes the page contents.
        return
    if not error:
        content = read(doc, b"index")
        if content:
            rendered = c.string_at(content)
            finish(doc, content)
    loop.quit()


cancel = bind("g_cancellable_new", ptr)()
GLib.timeout_add_seconds(15, loop.quit)
request(document, b"index", cancel, ready, None, None)
if not rendered:
    loop.run()
expected = b"Ayuda de Nuvasha Launcher" if sys.argv[1] == "es" else b"Nuvasha Launcher Help"
if expected not in rendered or b"first-game" not in rendered:
    sys.exit("Yelp did not render the expected Help index and first-game link")
print("PASS Yelp rendered", expected.decode())
