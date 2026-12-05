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
    assert.equal(count, 9) // HTML, JS, CSS, three kernels, three manifests
    assert.ok(total < 0x180000)
    for (const type of ['E78', 'E92', 'MPC561']) {
        const manifest = JSON.parse(fs.readFileSync(`dist/kernels/${type}.json`))
        const bytes = fs.readFileSync(`dist/${manifest.path}`)
        assert.equal(bytes.length, manifest.size)
        assert.equal(hash(bytes), manifest.sha256)
        if (type === 'E92') assert.match(manifest.releaseURL, /KernelMPC5674F/)
    }
})

test('release kernels retain their expected memory layouts and provenance', () => {
    for (const [manifest, type, repository, address, maxSize] of [
        ['E78', 'E78', 'KernelMPC5566', 0x40014000, 0xC000],
        ['MPC561', 'E38', 'KernelMPC561', 0x240000, 0x20000]
    ]) {
        const metadata = JSON.parse(fs.readFileSync(`dist/kernels/${manifest}.json`))
        assert.equal(metadata.path, `kernels/Kernel-${type}.bin`)
        assert.ok(metadata.releaseURL.startsWith(`https://github.com/FL0WL0W/${repository}/releases/tag/`))
        assert.ok(metadata.version)
        assert.equal(metadata.loadAddress, address)
        assert.equal(metadata.entryAddress, address)
        assert.ok(metadata.size > 0 && metadata.size <= maxSize)
        if (type === 'E38') {
            assert.equal(metadata.ramSize, 128 * 1024)
            assert.equal(metadata.readOnly, false)
        }
    }
})
