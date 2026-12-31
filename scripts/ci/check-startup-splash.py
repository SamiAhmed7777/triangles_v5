#!/usr/bin/env python3
"""Capture the actual GUI's splash and ordinary window on an isolated X server."""
import argparse
import base64
import json
import os
import sys
from pathlib import Path
import signal
import secrets
import socket
import urllib.request
import subprocess
import time
import cv2
import numpy as np


def frame():
    data = subprocess.check_output(['import', '-silent', '-window', 'root', 'png:-'], timeout=8)
    img = cv2.imdecode(np.frombuffer(data, dtype=np.uint8), cv2.IMREAD_COLOR)
    if img is None:
        raise RuntimeError('Unable to capture the X display')
    return img


def templates(art, edition):
    # Reduce the matching cost but search a range of sizes to tolerate DPI and
    # the renderer's aspect-preserving fit. Progress text covers only the very
    # bottom of the Qt image, so retain the edition title/subtitle above it.
    widths = [720] if edition == 'classic' else range(800, 1001, 10)
    for width in widths:
        height = round(width * art.shape[0] / art.shape[1])
        thumb = cv2.resize(art, (round(width / 3), round(height / 3)), interpolation=cv2.INTER_AREA)
        yield thumb[:round(thumb.shape[0] * .88)] if edition == 'classic' else thumb


def match(img, refs, scale=1):
    thumb = cv2.resize(img, (img.shape[1] // (3 * scale), img.shape[0] // (3 * scale)), interpolation=cv2.INTER_AREA)
    return max((cv2.minMaxLoc(cv2.matchTemplate(thumb, ref, cv2.TM_CCOEFF_NORMED))[1]
                for ref in refs if ref.shape[0] <= thumb.shape[0] and ref.shape[1] <= thumb.shape[1]), default=0.)


def window(title, visible=False):
    cmd = ['xdotool', 'search']
    if visible:
        cmd.append('--onlyvisible')
    result = subprocess.run(cmd + ['--name', '^' + title + '$'],
                            capture_output=True, text=True, timeout=4)
    ids = result.stdout.split()
    return ids[-1] if result.returncode == 0 and ids else None


def geometry(wid):
    raw = subprocess.check_output(['xdotool', 'getwindowgeometry', '--shell', wid],
                                  text=True, timeout=4)
    fields = dict(line.split('=', 1) for line in raw.splitlines() if '=' in line)
    return int(fields['WIDTH']), int(fields['HEIGHT'])


def wm_state(wid):
    return subprocess.check_output(['xprop', '-id', wid, 'WM_STATE'],
                                   text=True, timeout=4)


def run_variant(a, variant):
    # Each additional launch has a new home and X server. It inherits the
    # enclosing loopback-only network namespace and its own runtime directory.
    home = Path(os.environ['HOME']) / variant
    home.mkdir(mode=0o700)
    (home / 'runtime').mkdir(mode=0o700)
    env = os.environ.copy()
    env.update(HOME=str(home), XDG_RUNTIME_DIR=str(home / 'runtime'),
               XDG_CONFIG_HOME=str(home / 'config'), XDG_DATA_HOME=str(home / 'xdg-data'),
               XDG_CACHE_HOME=str(home / 'cache'))
    scale = 2 if variant == 'high-dpi-minimum' else 1
    env.update(QT_SCALE_FACTOR=str(scale), QT_ENABLE_HIGHDPI_SCALING='1',
               WINIT_X11_SCALE_FACTOR=str(scale))
    screen = '2560x1800x24' if scale == 2 else '1280x900x24'
    # Qt combines its X11 DPI-derived scale with QT_SCALE_FACTOR. Setting
    # both to 2 yielded a 4x wallet clipped by the 2x display. Exercise one
    # actual 2x Qt device scale, without multiplying a second DPI factor.
    # The Rust frontend's X11 scaling is unchanged.
    dpi = 192 if scale == 2 and a.edition == 'tri7' else 96
    if a.edition == 'classic':
        env.update(QT_FONT_DPI='96')
    command = ['xvfb-run', '-a', '-s', f'-screen 0 {screen} -dpi {dpi} -nolisten tcp',
               'bash', '-c', 'openbox >/dev/null 2>&1 & wm=$!; trap "kill $wm 2>/dev/null || true" EXIT; sleep 0.5; "$@"',
               'bash', sys.executable, str(Path(__file__).resolve()), a.edition,
               str(a.binary.resolve()), str(a.art.resolve()), str(a.output.resolve() / variant),
               '--case', variant]
    subprocess.run(command, env=env, check=True, timeout=110)


def main():
    p = argparse.ArgumentParser()
    p.add_argument('edition', choices=('classic', 'tri7'))
    p.add_argument('binary', type=Path)
    p.add_argument('art', type=Path)
    p.add_argument('output', type=Path)
    p.add_argument('--case', choices=('suite', 'normal', 'minimized', 'high-dpi-minimum'), default='suite')
    a = p.parse_args()
    # Fail closed before starting any wallet: the enclosing runner must have
    # entered a fresh network namespace with only loopback.
    interfaces = json.loads(subprocess.check_output(['ip', '-j', 'link', 'show'], timeout=5))
    if [link['ifname'] for link in interfaces] != ['lo']:
        raise RuntimeError('Refusing to launch wallet outside a loopback-only network namespace')
    if a.case == 'suite':
        a.case = 'normal'
        capture(a)
        run_variant(a, 'minimized')
        run_variant(a, 'high-dpi-minimum')
    else:
        capture(a)


def capture(a):
    art = cv2.imread(str(a.art), cv2.IMREAD_COLOR)
    if art is None or art.shape[1] <= art.shape[0]:
        raise RuntimeError('Invalid startup image')
    refs = list(templates(art, a.edition))
    a.output.mkdir(parents=True, exist_ok=True)
    home = Path(os.environ['HOME'])
    data = home / 'data'
    data.mkdir()
    title = 'Cryptographic Triangles Classic - Wallet' if a.edition == 'classic' else 'Cryptographic Triangles Tri7'
    scale = 2 if a.case == 'high-dpi-minimum' else 1
    args = [str(a.binary.resolve())]
    genesis_fixture = a.edition == 'classic' and a.case == 'normal'
    snapshot_sentinel = b'Disposable legacy snapshot; normal wallet startup must ignore it.\n'
    rpc_port = None
    rpc_password = None
    if a.edition == 'classic':
        # This is a disposable, no-egress GUI diagnostic, not normal network
        # operation. The production Tor boot cannot complete in this namespace.
        # Use the existing explicit recovery options, not a product-code change.
        args += ['-listen=0', '-connect=0', '-dnsseed=0', '-staking=0',
                 '-notor=1', '-recovery-mode=1', '-i2p=0', '-splash=1']
        if genesis_fixture:
            # Do not bypass IntroDialog::pickDataDirectory with -datadir.
            # Emulate the user's saved selection in the disposable QSettings
            # profile, and leave a legacy snapshot file/flags behind. Neither
            # should cause a download, prompt, import, or rename.
            config = Path(os.environ.get('XDG_CONFIG_HOME', str(home / '.config'))) / 'Triangles'
            config.mkdir(parents=True, exist_ok=True)
            (config / 'Triangles-Qt.conf').write_text(f'[General]\nstrDataDir={data}\n')
            (data / 'utxo-snapshot.bin').write_bytes(snapshot_sentinel)
            with socket.socket() as sock:
                sock.bind(('127.0.0.1', 0))
                rpc_port = sock.getsockname()[1]
            rpc_password = secrets.token_hex(32)
            args += ['-snapshot=1', '-bootstrap=1', '-acceptanylocalsnapshot=1',
                     '-server=1', '-rpcbind=127.0.0.1', f'-rpcport={rpc_port}',
                     '-rpcuser=fixture', f'-rpcpassword={rpc_password}']
        else:
            args.append(f'-datadir={data}')
    else:
        args += ['--wallet', str(data / 'wallet.dat'), '--state-dir', str(data), '--profile-dir', str(home / 'profile'), '--rpc', 'none']
    if a.case == 'minimized':
        args.append('-min')
    # Preserve diagnostics in the disposable fixture rather than throwing
    # away the Rust panic / Qt startup error. Never upload wallet files.
    stderr_path = home / 'wallet-stderr.log'
    with stderr_path.open('wb') as stderr:
        proc = subprocess.Popen(args, cwd=home, start_new_session=True,
                                stdout=subprocess.DEVNULL, stderr=stderr)
    try:
        deadline = time.monotonic() + 65
        seen = False
        normal_since = None
        minimized_since = None
        restored = False
        resized = False
        best = 0.
        while time.monotonic() < deadline:
            if proc.poll() is not None:
                raise RuntimeError(f'Wallet quit unexpectedly: {proc.returncode}')
            wid = window(title, visible=True)
            # TRI7 hosts the splash in its wallet window. Shrink before
            # capturing it so the high-DPI splash itself is tested at the
            # toolkit's declared minimum inner size.
            if scale == 2 and a.edition == 'tri7' and wid and not resized:
                print(f'High-DPI initial geometry: {geometry(wid)}', flush=True)
                subprocess.run(['xdotool', 'windowsize', wid, '200', '200'], check=True, timeout=4)
                resized = True
                time.sleep(.15)
            screenshot = frame()
            score = match(screenshot, refs, scale)
            if score > best:
                best = score
                # Retain the best candidate on failure, in addition to the
                # final frame, so a scale mismatch can be diagnosed visually.
                if a.case == 'high-dpi-minimum' and not seen:
                    cv2.imwrite(str(a.output / 'best-match.png'), screenshot)
            if a.case == 'minimized':
                if score >= .89:
                    raise RuntimeError('Startup artwork appeared during a minimized launch')
                if not restored:
                    hidden = window(title)
                    if hidden and 'Iconic' in wm_state(hidden):
                        minimized_since = minimized_since or time.monotonic()
                        if time.monotonic() - minimized_since > 1.5:
                            cv2.imwrite(str(a.output / 'minimized.png'), screenshot)
                            print('Verified iconic (minimized) wallet and no splash; restoring.', flush=True)
                            subprocess.run(['xdotool', 'windowactivate', hidden], check=True, timeout=4)
                            restored = True
                    else:
                        minimized_since = None
                elif wid:
                    normal_since = normal_since or time.monotonic()
                    if time.monotonic() - normal_since > 1.5:
                        cv2.imwrite(str(a.output / 'restored-wallet.png'), screenshot)
                        print('Minimized launch restored to normal branded wallet without splash.', flush=True)
                        return
                else:
                    normal_since = None
            elif score >= .89:
                if scale == 2 and a.edition == 'tri7':
                    if not wid or not resized:
                        continue
                    w, h = geometry(wid)
                    if not (2070 <= w <= 2100 and 1390 <= h <= 1420):
                        continue
                if not seen:
                    cv2.imwrite(str(a.output / 'startup.png'), screenshot)
                    print(f'Startup artwork visible, similarity {score:.3f}, scale {scale}', flush=True)
                seen = True
                normal_since = None
            elif seen and wid:
                normal_since = normal_since or time.monotonic()
                if time.monotonic() - normal_since > 1.5:
                    cv2.imwrite(str(a.output / 'wallet.png'), screenshot)
                    if scale == 2:
                        w, h = geometry(wid)
                        if a.edition == 'classic':
                            print(f'Qt high-DPI initial geometry: {w}x{h}', flush=True)
                            screen_h, screen_w = screenshot.shape[:2]
                            if not (1200 <= w <= screen_w and 900 <= h <= screen_h):
                                raise RuntimeError(f'Qt high-DPI window wrongly scaled or clipped: {w}x{h}')
                            subprocess.run(['xdotool', 'windowsize', wid, '200', '200'], check=True, timeout=4)
                            time.sleep(.7)
                            w, h = geometry(wid)
                            if not (400 <= w <= screen_w and 300 <= h <= screen_h):
                                raise RuntimeError(f'Qt layout did not enforce an on-screen usable minimum: {w}x{h}')
                        elif not (2070 <= w <= 2100 and 1390 <= h <= 1420):
                            raise RuntimeError(f'TRI7 high-DPI minimum geometry mismatch: {w}x{h}')
                        cv2.imwrite(str(a.output / 'minimum-wallet.png'), frame())
                        print(f'Minimum wallet geometry at scale 2: {w}x{h}', flush=True)
                    if genesis_fixture:
                        assert (data / 'utxo-snapshot.bin').read_bytes() == snapshot_sentinel, 'Legacy snapshot altered'
                        assert not list(data.glob('utxo-snapshot.bin.rejected.*')), 'Legacy snapshot renamed'
                        auth = base64.b64encode(f'fixture:{rpc_password}'.encode()).decode()
                        request = urllib.request.Request(f'http://127.0.0.1:{rpc_port}/',
                            json.dumps({'jsonrpc':'1.0','id':'fixture','method':'getblockcount','params':[]}).encode(),
                            {'Authorization': f'Basic {auth}', 'Content-Type':'application/json'})
                        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
                        for attempt in range(10):
                            try:
                                with opener.open(request, timeout=2) as reply:
                                    answer = json.load(reply)
                                assert answer.get('error') is None and answer.get('result') == 0, answer
                                break
                            except OSError:
                                if attempt == 9:
                                    raise
                                time.sleep(.2)
                        print('PASS: saved-directory wallet reaches genesis without consuming legacy snapshot or flags.', flush=True)
                    print('Startup artwork transitioned to the visible wallet window.', flush=True)
                    return
            else:
                normal_since = None
            time.sleep(.05)
        cv2.imwrite(str(a.output / 'last-frame.png'), screenshot)
        raise RuntimeError(f'No verified {a.case} acceptance; best similarity {best:.3f}')
    except Exception:
        # Only selected diagnostic lines (no state/config/wallet dumps) go to CI.
        if stderr_path.exists():
            for line in stderr_path.read_text(errors='replace').splitlines()[-100:]:
                if any(word in line.lower() for word in ('panic at', 'eframe failed', 'error', 'failed', 'glx', 'xkb')):
                    print(line[:1000], flush=True)
        try:
            cv2.imwrite(str(a.output / 'failure-frame.png'), frame())
        except Exception as capture_error:
            print(f'Failure frame unavailable: {capture_error}', flush=True)
        raise
    finally:
        try:
            os.killpg(proc.pid, signal.SIGTERM)
            proc.wait(timeout=5)
        except subprocess.TimeoutExpired:
            os.killpg(proc.pid, signal.SIGKILL)
            proc.wait()
        except ProcessLookupError:
            pass


if __name__ == '__main__':
    main()
