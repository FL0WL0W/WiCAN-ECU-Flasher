import test from 'node:test'
import assert from 'node:assert/strict'
import { APIError, fromHex } from '../src/api.js'
import { PROFILES, validateImage } from '../src/profiles.js'
import { flashFirmware, hash, kernelWriteChunks, planFlash, validateBlockMap } from '../src/flash.js'

const storage = () => { const values = new Map(); return { getItem: k => values.get(k) ?? null, setItem: (k, v) => values.set(k, v) } }
const kernel = new Uint8Array(4200).fill(0x55)
const metadata = { path: 'kernels/test.bin', size: kernel.length, sha256: hash(kernel) }
const kernelFetch = async () => new Response(kernel)
function device(type, { programmingTimeout = true, failWrite = false, corruptShadow = false, badVerification = false, matches = false } = {}) {
    const profile = PROFILES[type], events = []
    const image = new Uint8Array(profile.imageSize)
    for (let i = 0; i < image.length; ++i) image[i] = i % 251
    const current = image.slice(); if (!matches) { current[0] ^= 1; current[0x20000] ^= 1 }
    const shadow = new Uint8Array(profile.shadow.length).fill(0xA5)
    shadow.set([1, 2, 3, 4, 5, 6, 7, 8], profile.shadow.passwordOffset)
    let mode, readOffset = 0, writeOffset, maps = 0, hasBackup = false, transferCount = 0
    let busySent = false
    const regions = [{ id: 0, address: 0, length: 0x20000 }, { id: 1, address: 0x20000, length: image.length - 0x20000 }]
    const blockMap = () => regions.map(block => ({ ...block, sha256: hash(planFlashBytes(current, block, profile)) }))
    const api = {
        ready: Promise.resolve(),
        Close: async () => { events.push('close') },
        ecu: {
            UnlockECU: async () => { events.push('unlock') },
            EnableProgrammingMode: async () => { events.push('program'); if (programmingTimeout) throw new APIError('timeout', { errorCode: 2, httpStatus: 504 }) },
            WriteMemory: async ({ address, data }) => { events.push(['ram', address, data.length]); if (failWrite) throw new Error('RAM failed') },
            ExecuteMemory: async () => { events.push('execute') }
        },
        uds: {
            RequestUpload: async ({ address, size, dataFormatIdentifier }) => {
                assert.ok(events.includes('execute')); assert.equal(address, profile.shadow.address)
                assert.equal(size, shadow.length); assert.equal(dataFormatIdentifier, 0)
                events.push('shadow'); mode = 'upload'
            },
            TransferData: async ({ blockSequenceCounter, data }) => {
                if (mode === 'upload') {
                    const bytes = shadow.subarray(readOffset, readOffset + 1000); readOffset += bytes.length
                    return { payload: Uint8Array.from([corruptShadow ? 0 : blockSequenceCounter, ...bytes]) }
                }
                if (!busySent) { busySent = true; throw new APIError('busy', { negativeResponseCode: 0x21 }) }
                current.set(data, writeOffset); writeOffset += data.length; transferCount++
                return { payload: new Uint8Array([blockSequenceCounter]) }
            },
            RequestTransferExit: async () => { events.push(mode === 'upload' ? 'shadow-exit' : 'transfer-exit'); mode = null; return {} },
            GetFlashBlockMap: async () => {
                assert.ok(hasBackup); events.push('map'); maps++
                const blocks = blockMap()
                if (badVerification && maps > 1) blocks[0].sha256 = '0'.repeat(64)
                return { blocks }
            },
            QueueEraseFlashBlock: async ({ blockId }) => {
                assert.ok(hasBackup); events.push(['erase', blockId])
                const block = regions.find(b => b.id === blockId)
                current.fill(255, block.address, block.address + block.length)
                return { payload: new Uint8Array([1, 255, 1, blockId, 0]) }
            },
            RequestDownload: async ({ address }) => { events.push(['download', address]); mode = 'download'; writeOffset = address },
            MaximumBlockLength: async () => ({ value: 4095 })
        }
    }
    return { api, events, image, profile, onBackup(backup) { hasBackup = true; events.push('backup'); assert.equal(backup.password, '0102030405060708') }, get transfers() { return transferCount } }
}
function planFlashBytes(image, block, profile) {
    const bytes = image.slice(block.address, block.address + block.length)
    for (const [a, n] of profile.eccHoles) if (a >= block.address && a < block.address + block.length) bytes.fill(255, a - block.address, a - block.address + n)
    return bytes
}
for (const type of ['E78', 'E92']) test(`${type}: full workflow backs up shadow before hashes/erase and verifies every block`, async () => {
    const d = device(type), saved = storage()
    const result = await flashFirmware({ type, image: d.image, kernelMetadata: metadata, fetchImpl: kernelFetch,
        apiFactory: () => d.api, storage: saved, onBackup: d.onBackup, wait: async () => {} })
    assert.equal(result.writtenBlocks, 2)
    assert.equal(result.backup.passwordAddress, 0x00FFFDD8)
    assert.equal(fromHex(result.backup.shadow).length, d.profile.shadow.length)
    assert.ok(d.events.indexOf('execute') < d.events.indexOf('shadow'))
    assert.ok(d.events.indexOf('backup') < d.events.indexOf('map'))
    assert.deepEqual(d.events.filter(e => Array.isArray(e) && e[0] === 'erase'), [['erase', 1], ['erase', 0]])
    assert.equal(d.events.at(-1), 'close')
    assert.ok(d.transfers > 256) // sequence counter rollover exercised
    assert.equal(JSON.parse(saved.getItem('ShadowPasswords'))[0], '0102030405060708')
})
test('invalid images and corrupt kernel stop before opening a session', async () => {
    let opened = false
    const options = { type: 'E78', image: new Uint8Array(12), kernelMetadata: metadata, fetchImpl: kernelFetch, apiFactory: () => { opened = true } }
    await assert.rejects(flashFirmware(options), /full 3 MiB/)
    await assert.rejects(flashFirmware({ ...options, image: new Uint8Array(0x300000), kernelMetadata: { ...metadata, sha256: '0'.repeat(64) } }), /SHA-256/)
    assert.equal(opened, false)
    assert.throws(() => validateImage('E92', new Uint8Array(0x300000)), /full 4 MiB/)
})
for (const scenario of ['ram', 'shadow', 'storage']) test(`${scenario} failure stops before block map and erase`, async () => {
    const d = device('E78', { failWrite: scenario === 'ram', corruptShadow: scenario === 'shadow' })
    const saved = scenario === 'storage' ? { getItem: () => null, setItem: () => { throw new Error('quota') } } : storage()
    await assert.rejects(flashFirmware({ type: 'E78', image: d.image, kernelMetadata: metadata, fetchImpl: kernelFetch,
        apiFactory: () => d.api, storage: saved, onBackup: d.onBackup, wait: async () => {} }))
    assert.equal(d.events.includes('map'), false)
    assert.equal(d.events.some(e => Array.isArray(e) && e[0] === 'erase'), false)
    assert.equal(d.events.at(-1), 'close')
    if (scenario === 'ram') assert.equal(d.events.includes('execute'), false)
})
test('hash verification mismatch reports failure and closes session', async () => {
    const d = device('E78', { badVerification: true })
    await assert.rejects(flashFirmware({ type: 'E78', image: d.image, kernelMetadata: metadata, fetchImpl: kernelFetch,
        apiFactory: () => d.api, storage: storage(), onBackup: d.onBackup, wait: async () => {} }), /Verification failed/)
    assert.equal(d.events.at(-1), 'close')
})
test('kernel writes preserve tail-first descending order; malformed maps rejected', () => {
    const chunks = kernelWriteChunks(new Uint8Array(32716), 0x40014000)
    assert.equal(chunks.length, 17); assert.equal(chunks[0].data.length, 44)
    assert.equal(chunks.at(-1).address, 0x40014000)
    assert.equal(chunks.reduce((sum, chunk) => sum + chunk.data.length, 0), 32716)
    assert.throws(() => validateBlockMap([{ id: 0, address: 1, length: 0x300000, sha256: '0'.repeat(64) }], PROFILES.E78), /does not match/)
    assert.throws(() => validateBlockMap([{ id: 0, address: 0, length: 0x20000, sha256: '0'.repeat(64) }], PROFILES.E78), /complete firmware/)
})

test('matching hashes skip erase and programming and still verify', async () => {
    const d = device('E92', { matches: true })
    const result = await flashFirmware({ type: 'E92', image: d.image, kernelMetadata: metadata, fetchImpl: kernelFetch,
        apiFactory: () => d.api, storage: storage(), onBackup: d.onBackup, wait: async () => {} })
    assert.equal(result.writtenBlocks, 0)
    assert.equal(result.skippedBlocks, 2)
    assert.equal(d.events.some(e => Array.isArray(e) && e[0] === 'erase'), false)
    assert.equal(d.events.filter(e => e === 'map').length, 2)
})
