"""Exercise the installed notification item on a private Linux session bus."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

from gi.repository import Gio, GLib

WATCHER = "org.kde.StatusNotifierWatcher"
ITEM = "org.kde.StatusNotifierItem"
MENU = "com.canonical.dbusmenu"


def wait(predicate, message):
    end = time.monotonic() + 15
    context = GLib.MainContext.default()
    while time.monotonic() < end:
        while context.pending():
            context.iteration(False)
        if predicate():
            return
        time.sleep(.05)
    raise RuntimeError(message)


def check(engine, state):
    # The only client of this test bus is the engine and the mixer it opens.
    bus = Gio.bus_get_sync(Gio.BusType.SESSION)
    registrations = []
    schema = Gio.DBusNodeInfo.new_for_xml(f"""
        <node><interface name="{WATCHER}">
        <method name="RegisterStatusNotifierItem"><arg type="s" direction="in"/></method>
        </interface></node>""")

    def register(connection, sender, path, interface, method, params, invocation):
        registrations.append(params.unpack()[0])
        invocation.return_value(None)

    bus.register_object("/StatusNotifierWatcher", schema.interfaces[0], register, None, None)

    def watch():
        return Gio.bus_own_name_on_connection(bus, WATCHER, Gio.BusNameOwnerFlags.DO_NOT_QUEUE, None, None)

    def call(path, iface, method, signature, *args):
        return bus.call_sync(registrations[-1], path, iface, method, GLib.Variant(signature, args),
                             None, Gio.DBusCallFlags.NONE, 4000, None).unpack()

    handle = watch()
    wait(lambda: registrations, "No tray registration")
    props, = call("/StatusNotifierItem", "org.freedesktop.DBus.Properties", "GetAll", "(s)", ITEM)
    assert props["IconName"] == "orvia" and props["Status"] == "Active"
    menu = props["Menu"]

    def labels():
        _, layout = call(menu, MENU, "GetLayout", "(iias)", 0, -1, ["label"])
        return {key: attributes["label"] for key, attributes, _ in layout[2]}

    def activate(key):
        call(menu, MENU, "Event", "(isvu)", key, "clicked", GLib.Variant("s", ""), 0)

    wait(lambda: labels() == {1: "Open Orvia", 2: "Quit Orvia"}, "Missing tray commands")
    Gio.bus_unown_name(handle)
    handle = watch()
    wait(lambda: len(registrations) == 2, "Tray did not return after panel restart")
    (state / "new").write_text(json.dumps(dict(language="japanese", check_updates_automatically=False)))
    (state / "new").replace(state / "settings.json")
    wait(lambda: labels() == {1: "Orvia を開く", 2: "Orvia を終了"}, "Language did not change")
    activate(1)
    lease = state / "observe-window-waveform"
    wait(lease.exists, "Open did not launch the mixer")
    activate(2)
    wait(lambda: engine.poll() is not None and not lease.exists(), "Quit did not stop both processes")
    assert engine.returncode == 0
    Gio.bus_unown_name(handle)
    print("Tray registration, panel restart, localization, open and quit passed")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        state = Path(tmp, "orvia")
        state.mkdir()
        (state / "settings.json").write_text(json.dumps(dict(language="english", check_updates_automatically=False)))
        env = dict(os.environ, HOME=tmp, XDG_DATA_HOME=tmp, XDG_RUNTIME_DIR=tmp)
        engine = subprocess.Popen([sys.argv[1]], env=env)
        try:
            check(engine, state)
        finally:
            if engine.poll() is None:
                (state / f"stop-engine-{engine.pid}").touch()
                try:
                    engine.wait(timeout=6)
                except subprocess.TimeoutExpired:
                    engine.kill()
                    engine.wait()
            (state / "close-window").touch()
