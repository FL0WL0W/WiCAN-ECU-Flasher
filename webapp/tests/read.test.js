import test from 'node:test'
import assert from 'node:assert/strict'
import { hash, readFirmware } from '../src/flash.js'
import { PROFILES } from '../src/profiles.js'

const kernel = new Uint8Array(4200).fill(0x55)
const kernelMetadata = { path: 'kernels/test.bin', size: kernel.length, sha256: hash(kernel) }
const fetchImpl = async () => new Response(kernel)
function device(type, failure) {
    const events = [], sequences = [], image = new Uint8Array(PROFILES[type].imageSize)
    for (let i = 0; i < image.length; i++) image[i] = i % 251
    let offset = 0, exitCount = 0
    const api = {
        ready: Promise.resolve(),
        Close: async () => { events.push('close'); if (failure === 'close') throw new Error('close failed') },
        ecu: {
            UnlockECU: async () => { events.push('unlock') },
            SuppressBroadcastMessages: async () => { events.push('suppress') },
            EnableProgrammingMode: async () => { events.push('program') },
            WriteMemory: async () => { events.push('ram') },
            ExecuteMemory: async () => { events.push('execute') }
        },
        uds: {
            RequestUpload: async params => {
                assert.equal(events.at(-1), 'execute')
                assert.deepEqual(params, { address: 0, size: image.length, dataFormatIdentifier: 0 })
                events.push('upload')
            },
            TransferData: async ({ blockSequenceCounter }) => {
                sequences.push(blockSequenceCounter)
                if (failure === 'transport') throw new Error('CAN timeout')
                if (failure === 'empty') return { payload: Uint8Array.of(blockSequenceCounter) }
                if (failure === 'sequence') return { payload: Uint8Array.of((blockSequenceCounter + 1) & 255, 1) }
                if (failure === 'oversized') return { payload: new Uint8Array(image.length + 2).fill(blockSequenceCounter) }
                const data = image.subarray(offset, offset + 4093)
                offset += data.length
                return { payload: Uint8Array.from([blockSequenceCounter, ...data]) }
            },
            RequestTransferExit: async () => {
                events.push('exit'); exitCount++
                if (failure === 'exit') throw new Error('exit failed')
                if (!failure) assert.equal(offset, image.length)
            }
        }
    }
    return { api, events, image, sequences, get exitCount() { return exitCount } }
}
for (const type of ['E78', 'E92']) test(`${type}: reads exact full image with rollover and closes before returning`, async () => {
    const d = device(type), progress = []
    const result = await readFirmware({ type, kernelMetadata, fetchImpl, apiFactory: options => {
        assert.equal(options.type, type)
        assert.equal(options.baudRate, 500000)
        return d.api
    }, onProgress: p => progress.push(p), wait: async () => {} })
    assert.equal(result.type, type)
    assert.deepEqual(result.image, d.image)
    assert.ok(Number.isFinite(Date.parse(result.savedAt)))
    assert.equal(d.sequences[0], 1)
    assert.equal(d.sequences[255], 0)
    assert.equal(d.sequences[256], 1)
    assert.deepEqual(d.events.slice(-2), ['exit', 'close'])
    assert.equal(d.exitCount, 1)
    assert.equal(progress.at(-1).progress, 1)
    for (let i = 1; i < progress.length; i++) assert.ok(progress[i].progress >= progress[i - 1].progress)
    // The mock deliberately exposes no erase, FlashBlock or RequestDownload.
})
for (const failure of ['empty', 'sequence', 'oversized', 'transport', 'exit']) test(`${failure}: rejects read, attempts transfer cleanup, and closes`, async () => {
    const d = device('E78', failure), progress = []
    await assert.rejects(readFirmware({ type: 'E78', kernelMetadata, fetchImpl, apiFactory: () => d.api,
        onProgress: p => progress.push(p), wait: async () => {} }))
    assert.equal(d.events.at(-1), 'close')
    assert.ok(d.exitCount >= 1)
    assert.ok(progress.every(p => p.progress < 1))
})
test('bad ECU type or corrupt kernel does not open a session', async () => {
    let opened = false
    const options = { kernelMetadata, fetchImpl, apiFactory: () => { opened = true } }
    await assert.rejects(readFirmware({ ...options, type: 'E38' }), /Select E78 or E92/)
    await assert.rejects(readFirmware({ ...options, type: 'E78', kernelMetadata: { ...kernelMetadata, sha256: '0'.repeat(64) } }), /SHA-256/)
    assert.equal(opened, false)
})
test('session cleanup failure preserves the complete firmware for download', async () => {
    const d = device('E78', 'close'), progress = []
    const result = await readFirmware({ type: 'E78', kernelMetadata, fetchImpl, apiFactory: () => d.api,
        onProgress: p => progress.push(p), wait: async () => {} })
    assert.deepEqual(result.image, d.image)
    assert.match(progress.at(-1).message, /session cleanup failed/)
})
