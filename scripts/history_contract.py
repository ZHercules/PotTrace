"""Shared release checks for the protected history reader in both players."""
import json


def require_history_reader(manifest, read):
    version = tuple(map(int, manifest['Version'].split('-', 1)[0].split('.')))
    if version < (0, 4, 0):
        return
    if manifest.get('HistoryProbe') is not True:
        raise ValueError('Missing history compatibility probe')
    config = 'app/PotTrace.runtimeconfig.json'
    required = {config, 'app/PotTrace.Storage.dll', 'app/Sodium.Core.dll',
                'app/e_sqlcipher.dll', 'app/libsodium.dll', 'app/SQLitePCLRaw.provider.e_sqlcipher.dll'}
    missing = required.difference(f['Path'] for f in manifest['Files'])
    if missing:
        raise ValueError('Missing history components: ' + ', '.join(sorted(missing)))
    options = json.loads(read(config)).get('runtimeOptions', {})
    if options.get('configProperties', {}).get('PotTrace.HistoryFormat') != 'PTC1':
        raise ValueError('Unsupported protected history format')
