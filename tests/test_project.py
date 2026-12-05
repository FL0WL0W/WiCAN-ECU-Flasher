import importlib.util
import json
from pathlib import Path
import re
import struct
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location('mkmmrofs', ROOT / 'tools/mkmmrofs.py')
mmrofs = importlib.util.module_from_spec(spec)
spec.loader.exec_module(mmrofs)


class ProjectTests(unittest.TestCase):
    def test_mmrofs_image(self):
        with tempfile.TemporaryDirectory() as tmp:
            directory = Path(tmp)
            (directory / 'assets').mkdir()
            (directory / 'assets/a.js').write_bytes(b'\x00\xffABC')
            (directory / 'index.html').write_bytes(b'hello')
            (directory / 'empty').write_bytes(b'')
            image = mmrofs.pack(directory, 0x190000)
            self.assertEqual(len(image), 0x190000)
            self.assertEqual(image, mmrofs.pack(directory, 0x190000))
            expected = {'assets/a.js': b'\x00\xffABC', 'empty': b'', 'index.html': b'hello'}
            for index, (name, data) in enumerate(expected.items()):
                state, reserved, length, hash_, offset, size, mtime, ctime, old, dst = struct.unpack_from('<BBH7I', image, index * 32)
                self.assertEqual((state, reserved), (7, 255))
                self.assertEqual((old, dst, mtime, ctime), (0xFFFFFFFF,) * 4)
                self.assertEqual(offset % 4096, 0)
                self.assertGreaterEqual(offset, 0x10000)
                self.assertEqual(hash_, mmrofs.fnv1a(name.encode()))
                self.assertEqual(image[offset:offset + length], name.encode())
                self.assertEqual(image[offset + length:offset + size], data)
            self.assertEqual(image[3 * 32:0x10000], b'\xff' * (0x10000 - 3 * 32))
            with self.assertRaises(ValueError):
                mmrofs.pack(directory, 0x11000)  # three files require three blocks
            (directory / 'escape').symlink_to('/etc/hosts')
            with self.assertRaises(ValueError):
                mmrofs.pack(directory, 0x190000)

    def test_site_asset_mounts(self):
        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp) / 'first', Path(tmp) / 'second'
            first.mkdir(); second.mkdir()
            (first / 'index.html').write_bytes(b'flasher')
            (second / 'index.html').write_bytes(b'efigenie')
            image = mmrofs.pack(first, 0x270000, 'Flasher', [(second, 'EFIGenie')])
            entries = {}
            for index in range(2):
                _, _, length, _, offset, size, *_ = mmrofs.ENTRY.unpack_from(image, index * 32)
                entries[image[offset:offset+length].decode()] = image[offset+length:offset+size]
            self.assertEqual(entries, {'Flasher/index.html': b'flasher', 'EFIGenie/index.html': b'efigenie'})
            with self.assertRaises(ValueError):
                mmrofs.pack(first, 0x270000, '../Flasher')
            with self.assertRaises(ValueError):
                mmrofs.pack(first, 0x270000, 'Flasher', [(second, 'Flasher')])

    def test_api_and_curl_cover_pinned_interfaces(self):
        sources = ROOT / 'build/_deps/ecuservice-src'
        self.assertTrue(sources.is_dir(), 'run idf.py build first')
        api = (ROOT / 'main/api.cpp').read_text()
        readme = (ROOT / 'README.md').read_text()
        for interface, family in [('IECUService', 'ecu'), ('UDS', 'uds')]:
            header = (sources / 'include' / (interface + '.h')).read_text()
            header = re.split(r'class\s+' + interface + r'\s*\{', header)[1].split('private:')[0]
            names = set(re.findall(r'(?:ECUServiceErrorCode|UDSResponse|bool|size_t)\s+(\w+)\s*\(', header))
            self.assertEqual(len(names), 12 if family == 'ecu' else 33)
            for name in names:
                self.assertIn(f'method == "{name}"', api)
                self.assertRegex(readme, rf'(?m)^{family} {name} ')

    def test_factory_partition_layout(self):
        expected = [('nvs', 0x9000, 0x5000), ('factory', 0x10000, 0x180000),
                    ('storage', 0x190000, 0x270000)]
        actual = []
        for line in (ROOT / 'partitions.csv').read_text().splitlines():
            if line.startswith('#') or not line.strip():
                continue
            fields = [v.strip() for v in line.split(',')]
            actual.append((fields[0], int(fields[3], 0), int(fields[4], 0)))
        self.assertEqual(actual, expected)
        self.assertEqual(actual[-1][1] + actual[-1][2], 4 * 1024 * 1024)

    def test_ap_does_not_offer_fallback_dns(self):
        defaults = (ROOT / 'sdkconfig.defaults').read_text()
        self.assertIn('CONFIG_LWIP_DHCPS_ADD_DNS=n', defaults)
        built = (ROOT / 'build/config/sdkconfig.h').read_text()
        self.assertNotIn('#define CONFIG_LWIP_DHCPS_ADD_DNS 1', built)

    def test_flash_metadata_contains_factory_and_storage(self):
        path = ROOT / 'build/flasher_args.json'
        self.assertTrue(path.exists(), 'run idf.py build first')
        # Detect duplicate object keys as well as incorrect offsets.
        def unique(pairs):
            result = {}
            for key, value in pairs:
                self.assertNotIn(key, result)
                result[key] = value
            return result
        config = json.loads(path.read_text(), object_pairs_hook=unique)
        self.assertEqual(int(config['app']['offset'], 0), 0x10000)
        self.assertIn('0x190000', config['flash_files'])
        self.assertNotIn('0x270000', config['flash_files'])
        args = (ROOT / 'build/flash_app_args').read_text()
        self.assertNotIn('0x1a0000', args)
        self.assertEqual(args.count('WiCAN-ECU-Flasher.bin'), 1)
        self.assertIn('0x10000 WiCAN-ECU-Flasher.bin', args)
        self.assertLessEqual((ROOT / 'build/WiCAN-ECU-Flasher.bin').stat().st_size, 0x180000)


if __name__ == '__main__':
    unittest.main()
