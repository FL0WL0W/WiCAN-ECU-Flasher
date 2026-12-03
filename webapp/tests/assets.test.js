import test from 'node:test'
import assert from 'node:assert/strict'
import fs from 'node:fs'
import path from 'node:path'
import { gunzipSync } from 'node:zlib'
import { hash } from '../src/flash.js'

test('every webpack asset has an identical gzip counterpart; release manifests match binaries', () => {
    let count = 0, total = 0
    function visit(directory) {
        for (const item of fs.readdirSync(directory, { withFileTypes: true })) {
            const full = path.join(directory, item.name)
            if (item.isDirectory()) { visit(full); continue }
            const relative = path.relative('dist', full)
            const plain = fs.readFileSync(full), packed = fs.readFileSync(path.join('distGZ', relative + '.gz'))
            assert.deepEqual(gunzipSync(packed), plain)
            total += packed.length; count++
        }
    }
    visit('dist')
    assert.equal(count, 7) // HTML, JS, CSS, two kernels, two manifests
    assert.ok(total < 0x180000)
    for (const type of ['E78', 'E92']) {
        const manifest = JSON.parse(fs.readFileSync(`dist/kernels/${type}.json`))
        const bytes = fs.readFileSync(`dist/${manifest.path}`)
        assert.equal(bytes.length, manifest.size)
        assert.equal(hash(bytes), manifest.sha256)
        assert.match(manifest.releaseURL, type === 'E78' ? /KernelMPC5566/ : /KernelMPC5674F/)
    }
})
