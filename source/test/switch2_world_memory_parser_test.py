import importlib.util
from pathlib import Path
import unittest

path = Path(__file__).resolve().parents[2] / 'scripts/switch2/analyze_world_memory.py'
spec = importlib.util.spec_from_file_location('world_memory', path)
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


def record(event=1, **changes):
    fields = dict(event=event, phase='planet-before-load', world='"a world"', thread=12,
                  snapshot=1, charged=1048576, **{'partial-retained': 65536,
                  'global-span-cache': 0, 'assets-snapshot': 1, 'image-payload': 512,
                  'sdk-free-lower-bound': 2097152, 'sdk-metrics': 1})
    fields.update(changes)
    return '[world-memory] ' + ' '.join(f'{key}={value}' for key, value in fields.items())


class WorldMemoryParserTest(unittest.TestCase):
    def test_quoted_world_and_unknown_fields(self):
        rows, invalid = module.parse_snapshots(record(extra=42))
        self.assertEqual((rows[0]['world'], rows[0]['extra'], invalid), ('a world', 42, 0))

    def test_busy_snapshots_are_unavailable_not_zero(self):
        rows, _ = module.parse_snapshots(record(snapshot=0, **{'assets-snapshot': 0}))
        self.assertEqual(module.mib(rows[0], 'charged'), '-')
        self.assertEqual(module.mib(rows[0], 'image-payload', 'assets-snapshot'), '-')

    def test_append_across_runs_and_truncation(self):
        rows, invalid = module.parse_snapshots('\n'.join([record(), record(2), 'other output',
                                                         '[world-memory] event=3 phase=broken', record()]))
        self.assertEqual([r['run'] for r in rows], [1, 1, 2])
        self.assertEqual(invalid, 1)

    def test_corrupt_numeric_fields(self):
        rows, invalid = module.parse_snapshots(record(charged='garbage'))
        self.assertEqual((rows, invalid), ([], 1))

    def test_lua_cache_missing_busy_and_complete(self):
        self.assertEqual(module.lua_cache_mib({}), '-')
        fields={'lua-cache-snapshot':1,'lua-code-capacity':1048576}
        self.assertEqual(module.lua_cache_mib(fields), '1.0')
        self.assertEqual(module.lua_cache_mib(dict(fields, **{'lua-caches-busy':1})), '>=1.0')
        self.assertEqual(module.lua_cache_mib(dict(fields, **{'lua-caches-overflow':1})), '>=1.0')

    def test_owner_samples_stale_and_missing(self):
        self.assertEqual(module.owner_mib({}, 'lua-vm'), '-')
        row={'retained-snapshot':1,'lua-vm-bytes':2097152}
        self.assertEqual(module.owner_mib(row, 'lua-vm'), '2.0')
        self.assertEqual(module.owner_mib(dict(row, **{'lua-vm-stale':1}), 'lua-vm'), '~2.0')


if __name__ == '__main__':
    unittest.main()
