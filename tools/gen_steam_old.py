#!/usr/bin/env python3
"""Write third_party/steam_api_old.json: the Steam interfaces of 2009 and 2010 that
Left 4 Dead uses, which no steam_api.json describes. Methods, their order and their
types come from the tables of Valve's Proton (lsteamclient/winISteam*.c)."""
import json
import re
import urllib.request
from pathlib import Path

SOURCE = 'https://raw.githubusercontent.com/ValveSoftware/Proton/proton_9.0/lsteamclient/winISteam{}.c'
WANTED = {
    'Client': ['SteamClient009'], 'User': ['SteamUser013', 'SteamUser014'],
    'Friends': ['SteamFriends005', 'SteamFriends007'], 'Utils': ['SteamUtils004', 'SteamUtils005'],
    'Matchmaking': ['SteamMatchMaking007', 'SteamMatchMaking008'],
    'UserStats': ['STEAMUSERSTATS_INTERFACE_VERSION007'], 'Apps': ['STEAMAPPS_INTERFACE_VERSION003'],
    'Networking': ['SteamNetworking003', 'SteamNetworking004'],
    'RemoteStorage': ['STEAMREMOTESTORAGE_INTERFACE_VERSION002'],
    'GameServer': ['SteamGameServer009', 'SteamGameServer010'],
    'MasterServerUpdater': ['SteamMasterServerUpdater001'],
}

def sdk_type(t, result=False):
    """The Steamworks name of a Proton type."""
    t = re.sub(r'/\*.*?\*/ ?', '', t)
    t = re.sub(r'\bu?int(8|16|32|64)_t\b', lambda m: m[0][:-2], t).strip()
    if t == 'int8': return 'bool'
    if 'w_steam_iface' in t: return 'void *' if result else 'ISteamObject *'
    return t

def param(p):
    if '(*' in p: return {'paramname': 'pFunction', 'paramtype': 'FnHook'}
    m = re.fullmatch(r'(.*?)(\w+)', p.strip())
    return {'paramname': m[2], 'paramtype': sdk_type(m[1])}

interfaces = []
for cls, versions in WANTED.items():
    text = urllib.request.urlopen(SOURCE.format(cls)).read().decode()
    for v in versions:
        methods = []
        for name in re.findall(rf'VTABLE_ADD_FUNC\(winISteam{cls}_{v}_(\w+)\)', text):
            ret, args = re.search(rf'^(.*?) ?__thiscall winISteam{cls}_{v}_{name}\((.*)\)$', text, re.M).groups()
            args = re.split(r', (?![^()]*\))', args)[1:]       # without this
            if args and args[0].endswith('_ret'):            # a struct by hidden pointer on Windows
                ret = args.pop(0).replace('*_ret', '')
            methods.append({'methodname': re.sub(r'_\d$', '', name), 'methodname_flat': None,
                            'returntype': sdk_type(ret, True), 'params': [param(a) for a in args]})
        # Windows compilers put overloads into the table in reverse, the Mac's did not
        k = 0
        while k < len(methods):
            n = k + 1
            while n < len(methods) and methods[n]['methodname'] == methods[k]['methodname']: n += 1
            methods[k:n] = methods[k:n][::-1]
            k = n
        interfaces.append({'classname': 'ISteam' + cls, 'version_string': v, 'methods': methods})
Path('third_party/steam_api_old.json').write_text(json.dumps(
    {'typedefs': [], 'enums': [], 'structs': [], 'callback_structs': [], 'interfaces': interfaces}, indent=1) + '\n')
