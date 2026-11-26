#!/usr/bin/env python3
"""Link a handheld's card to RetroAchievements from a PC with internet.

usage: python ra_card_link.py [SD root, default F:/]

Works on <SD>/ports/dynabrocollection. The account comes from, in order:
  1. retroachievements_cuenta.txt next to launch.sh (usuario= / contrasena=).
     The password is used once (the same login rcheevos sends) and is then
     removed from the file.
  2. The token already on the card (user/retroachievements.auth).
  3. The ReKHCoM port on the same card (ports/rekhcomga36), when it is
     linked to an account.
Then, for Dyna Brothers and Dyna Brothers 2 Special, it:
  - caches the achievement sets and your unlocks in user/ra-cache, so the
    console evaluates and pops achievements with no network;
  - downloads every badge image to user/ra-cache/badges;
  - sends the unlocks the console queued (user/retroachievements_pending.txt)
    with their real age, and removes the ones the server accepted.
Neither the password nor the token is ever printed.
"""
import hashlib
import json
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

GAMES = {  # whole-file MD5 of the original cartridges (RC_CONSOLE_MEGA_DRIVE)
    '909e835620e1ee74862b759a3bf81ff6': 'Dyna Brothers',
    '53f0bcf292f2b7a01d11b2061abb92e7': 'Dyna Brothers 2 Special',
}
SERVER = 'https://retroachievements.org/dorequest.php'
MEDIA = 'https://media.retroachievements.org/Badge/'
AGENT = 'DynaBroCollection rcheevos/12.5'


def post(params):
    body = urllib.parse.urlencode(params).encode()
    request = urllib.request.Request(SERVER, data=body, method='POST', headers={
        'Content-Type': 'application/x-www-form-urlencoded', 'User-Agent': AGENT})
    with urllib.request.urlopen(request, timeout=30) as response:
        return response.read()


def get(url):
    request = urllib.request.Request(url, headers={'User-Agent': AGENT})
    with urllib.request.urlopen(request, timeout=30) as response:
        return response.read()


def read_auth(path):
    data = path.read_bytes() if path.is_file() else b''
    if len(data) != 256 or data[127] or data[255]:
        return None, None
    user, token = data[:128].rstrip(b'\0').decode(), data[128:].rstrip(b'\0').decode()
    return (user, token) if user and token else (None, None)


def main():
    root = Path(sys.argv[1] if len(sys.argv) > 1 else 'F:/')
    game = root / 'ports' / 'dynabrocollection'
    user_dir = game / 'user'
    if not game.is_dir():
        raise SystemExit(f'No encuentro {game}. Pon la SD y vuelve a intentarlo.')
    user_dir.mkdir(exist_ok=True)
    auth = user_dir / 'retroachievements.auth'
    account = game / 'retroachievements_cuenta.txt'

    user = token = None
    if account.is_file():
        name = password = ''
        for line in account.read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('#') or '=' not in line:
                continue
            key, value = line.split('=', 1)
            key = key.strip().lower()
            if key in ('usuario', 'user', 'username'):
                name = value.strip()
            elif key in ('contrasena', 'contraseña', 'password'):
                password = value.rstrip('\r\n')
        if name and password:
            reply = json.loads(post({'r': 'login2', 'u': name, 'p': password}).decode('utf-8', 'replace'))
            password = None
            if not reply.get('Success') or not reply.get('Token'):
                raise SystemExit('RetroAchievements rechazo el inicio de sesion: ' +
                                 str(reply.get('Error', 'sin detalle')) + '. La tarjeta no se modifico.')
            user, token = str(reply.get('User') or name), str(reply['Token'])
            account.write_text(f'usuario={user}\n# Sesion iniciada desde el PC: la contrasena se borro.\n',
                               encoding='utf-8', newline='\n')
    if not user:
        user, token = read_auth(auth)
    if not user:
        user, token = read_auth(root / 'ports' / 'rekhcomga36' / 'retroachievements.auth')
        if user:
            print(f'Uso la cuenta {user} ya vinculada por ReKHCoM en esta tarjeta.')
    if not user:
        raise SystemExit(f'Crea {account} con usuario= y contrasena= y vuelve a ejecutar.')
    if len(user.encode()) >= 128 or len(token.encode()) >= 128:
        raise SystemExit('Respuesta inesperada del servidor. La tarjeta no se modifico.')

    auth.write_bytes(user.encode().ljust(128, b'\0') + token.encode().ljust(128, b'\0'))
    ini = user_dir / 'retroachievements.ini'
    submit = '1'
    if ini.is_file():
        for line in ini.read_text(encoding='utf-8', errors='replace').splitlines():
            if line.startswith('submit='):
                submit = line.split('=', 1)[1].strip() or '1'
    ini.write_text(f'enabled=1\nusername={user}\nsubmit={submit}\n', newline='\n')

    cache = user_dir / 'ra-cache'
    badges = cache / 'badges'
    badges.mkdir(parents=True, exist_ok=True)
    for md5, title in GAMES.items():
        raw = post({'r': 'achievementsets', 'u': user, 't': token, 'm': md5})
        sets = json.loads(raw.decode('utf-8', 'replace'))
        if not sets.get('Success') or not sets.get('GameId'):
            print(f'{title}: RetroAchievements no reconoce esta ROM ({sets.get("Error", "sin set")}).')
            continue
        (cache / f'achievementsets-{md5}.json').write_bytes(raw)
        game_id = int(sets['GameId'])
        names = []
        for subset in sets.get('Sets') or []:
            for a in subset.get('Achievements') or []:
                if a.get('BadgeName'):
                    names.append(str(a['BadgeName']))
        unlocks = json.loads(post({'r': 'unlocks', 'u': user, 't': token, 'g': game_id, 'h': 0}).decode())
        ids = [int(i) for i in unlocks.get('UserUnlocks') or []] if unlocks.get('Success') else []
        session = {'Success': True, 'Unlocks': [{'ID': i, 'When': 0} for i in ids],
                   'HardcoreUnlocks': [], 'ServerNow': int(time.time())}
        (cache / f'startsession-{game_id}.json').write_text(json.dumps(session, separators=(',', ':')),
                                                            newline='\n')
        fetched = 0
        for name in names:
            if not name.isalnum():
                continue
            for suffix in ('', '_lock'):
                target = badges / f'{name}{suffix}.png'
                if target.is_file():
                    continue
                try:
                    data = get(f'{MEDIA}{name}{suffix}.png')
                except Exception:
                    continue
                if data[:4] == b'\x89PNG':
                    target.write_bytes(data)
                    fetched += 1
        print(f'{title}: {len(names)} logros, {len(ids)} ya desbloqueados en tu cuenta, {fetched} insignias nuevas.')

    pending = user_dir / 'retroachievements_pending.txt'
    if pending.is_file():
        lines = pending.read_text(encoding='utf-8', errors='replace').splitlines()
        owner, rest, sent = (lines[0].strip() if lines else ''), [], 0
        now = int(time.time())
        for line in lines[1:]:
            parts = line.split()
            if len(parts) != 2 or not parts[0].isdigit():
                continue
            achievement, when = int(parts[0]), int(parts[1])
            if owner != user:
                rest.append(line)
                continue
            age = max(0, min(now - when, 0x7FFFFFFF))
            signature = f'{achievement}{user}0' + (f'{achievement}{age}' if age else '')
            params = {'r': 'awardachievement', 'u': user, 't': token, 'a': achievement, 'h': 0}
            if age:
                params['o'] = age
            params['v'] = hashlib.md5(signature.encode()).hexdigest()
            try:
                reply = json.loads(post(params).decode('utf-8', 'replace'))
            except Exception:
                rest.append(line)
                continue
            if reply.get('Success') or reply.get('AchievementID') == achievement:
                sent += 1
            else:
                rest.append(line)
        pending.write_text((owner + '\n' + '\n'.join(rest) + '\n') if rest else '', newline='\n')
        print(f'Logros de la consola enviados: {sent}; pendientes: {len(rest)}.')
    token = None
    print(f'Listo: la tarjeta queda vinculada a {user}. Los logros funcionan en la consola aunque no tenga red.')


if __name__ == '__main__':
    main()
