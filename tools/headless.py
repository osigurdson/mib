"""Private Mutter session for driving the real Wayland client."""
from contextlib import contextmanager
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


@contextmanager
def desktop(run_dir):
    try:
        from gi.repository import Gio, GLib
    except ImportError:
        raise SystemExit('Test-only dependency missing: Python PyGObject (gi.repository.Gio)')
    bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
    # Wayland socket paths are limited to 108 bytes, so the runtime directory stays short.
    runtime = Path(tempfile.mkdtemp(prefix='mib-wl-'))
    env = dict(os.environ, XDG_RUNTIME_DIR=str(runtime), XDG_CONFIG_HOME=str(run_dir / 'config'),
               XDG_DATA_HOME=str(run_dir / 'data'), XDG_CACHE_HOME=str(run_dir / 'cache'),
               XDG_STATE_HOME=str(run_dir / 'state'), GSETTINGS_BACKEND='memory',
               GIO_USE_VFS='local', MIB_OCR='0', WAYLAND_DISPLAY='wayland-0')
    env.pop('DISPLAY', None)
    env.pop('WAYLAND_SOCKET', None)
    env.pop('WAYLAND_DEBUG', None)
    context = GLib.MainContext.default()

    def pump(duration=.015):
        until = time.monotonic() + duration
        while time.monotonic() < until:
            while context.pending():
                context.iteration(False)
            time.sleep(.002)

    def wait_for(predicate, description, timeout=6):
        until = time.monotonic() + timeout
        while time.monotonic() < until:
            if predicate():
                return
            pump(.01)
        raise TimeoutError(description)

    def has_remote_desktop():
        return bus.call_sync('org.freedesktop.DBus', '/org/freedesktop/DBus', 'org.freedesktop.DBus',
                             'NameHasOwner', GLib.Variant('(s)', ('org.gnome.Mutter.RemoteDesktop',)),
                             None, Gio.DBusCallFlags.NONE, 1000, None).unpack()[0]

    if has_remote_desktop():
        raise RuntimeError('Refusing to attach to an existing compositor')
    compositor_log = (run_dir / 'mutter.log').open('w')
    compositor = subprocess.Popen(['mutter', '--headless', '--wayland', '--no-x11', '--wayland-display',
                                   'wayland-0', '--virtual-monitor', '1280x800'],
                                  env=env, stdout=compositor_log, stderr=compositor_log)
    try:
        def ready():
            if compositor.poll() is not None:
                raise RuntimeError('Mutter exited; see ' + str(run_dir / 'mutter.log'))
            return has_remote_desktop() and (runtime / 'wayland-0').exists()
        wait_for(ready, 'private Wayland compositor', 15)

        def remote(path, interface, method, params=None):
            return bus.call_sync('org.gnome.Mutter.RemoteDesktop', path, interface, method, params,
                                 None, Gio.DBusCallFlags.NONE, 3000, None)
        session = remote('/org/gnome/Mutter/RemoteDesktop', 'org.gnome.Mutter.RemoteDesktop',
                         'CreateSession').unpack()[0]

        def call(method, params=None):
            return remote(session, 'org.gnome.Mutter.RemoteDesktop.Session', method, params)

        def keysym(symbol, pressed):
            call('NotifyKeyboardKeysym', GLib.Variant('(ub)', (symbol, pressed)))

        def tap(symbol):
            keysym(symbol, True)
            keysym(symbol, False)
            pump(.004)

        call('Start')
        tap(0xffe1)  # Create the virtual keyboard before mib binds wl_seat.
        yield env, tap, keysym, pump, wait_for
    finally:
        compositor.terminate()
        try:
            compositor.wait(5)
        except subprocess.TimeoutExpired:
            compositor.kill()
        compositor_log.close()
        shutil.rmtree(runtime, ignore_errors=True)
