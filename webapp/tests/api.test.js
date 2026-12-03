import test from 'node:test'
import assert from 'node:assert/strict'
import fs from 'node:fs'
import WiCANAPI, { APIError, ECU_METHODS, UDS_METHODS } from '../src/api.js'

const response = (body, status = 200) => new Response(JSON.stringify(body), { status, headers: { 'Content-Type': 'application/json' } })
function mockFetch() {
    const calls = []
    let fail = null
    const fetchImpl = async (path, options) => {
        calls.push({ path, ...options, params: options.body && options.headers?.['Content-Type'] === 'application/json' ? JSON.parse(options.body) : undefined })
        if (path.endsWith('/api/open')) return response({ instanceId: 'session-123' }, 201)
        if (path.endsWith('/api/instances')) return response({ instances: [] })
        if (fail) return response(fail.body, fail.status)
        return response({ ok: true, payload: '0102', data: 'aabb' })
    }
    return { calls, fetchImpl, setFail(value) { fail = value } }
}
test('constructor opens configured session; calls encode binary and close in order', async () => {
    const mock = mockFetch()
    const api = new WiCANAPI({ type: 'E92', baudRate: 250000, txId: 0x700, rxId: 0x708, fetchImpl: mock.fetchImpl })
    await api.ready
    assert.equal(mock.calls.length, 1)
    assert.deepEqual(mock.calls[0].params, { type: 'E92', baudRate: 250000, txId: 0x700, rxId: 0x708, extended: false, responseTimeoutMs: 1000, responsePendingTimeoutMs: 10000 })
    const result = await api.WriteMemory(0x40010000, new Uint8Array([0, 255, 128]))
    assert.equal(mock.calls[1].path, '/api/instances/session-123/ecu/WriteMemory?address=1073807360')
    assert.equal(mock.calls[1].headers['Content-Type'], 'application/octet-stream')
    assert.deepEqual(mock.calls[1].body, new Uint8Array([0,255,128]))
    assert.deepEqual(result.payload, new Uint8Array([1, 2]))
    await api.uds.ReadDataByIdentifier({ identifiers: new Uint16Array([0xF190]) })
    assert.deepEqual(mock.calls.at(-1).params.identifiers, [0xF190])
    await api.uds.ReadMemoryByAddress({ address: 0xFFFFFFFFFFFFFFFFn, size: 8 })
    assert.equal(mock.calls.at(-1).params.address, '18446744073709551615')
    await api.ListInstances()
    const write = api.WriteMemory(0x40010000, new Uint8Array([1]))
    const close = api.Close()
    await assert.rejects(api.UnlockECU(), /closed/)
    await write; await close
    assert.equal(mock.calls.at(-1).path, '/api/close')
    assert.equal(api.instanceId, null)
    const count = mock.calls.length
    await api.Close(); assert.equal(mock.calls.length, count)
})
test('HTTP/protocol errors retain NRC, timeout and stale-session information', async () => {
    const mock = mockFetch(), api = new WiCANAPI({ fetchImpl: mock.fetchImpl })
    await api.ready
    mock.setFail({ status: 422, body: { ok: false, status: 'NegativeResponse', negativeResponseCode: 0x21 } })
    await assert.rejects(api.uds.TransferData({ blockSequenceCounter: 1 }), e => e instanceof APIError && e.negativeResponseCode === 0x21)
    mock.setFail({ status: 504, body: { ok: false, errorCode: 2 } })
    await assert.rejects(api.EnableProgrammingMode(), e => e.timeout)
    mock.setFail({ status: 404, body: { ok: false, error: 'unknown or evicted instanceId' } })
    await assert.rejects(api.UnlockECU(), e => e.httpStatus === 404)
    const count = mock.calls.length
    await assert.rejects(api.UnlockECU(), /unavailable/)
    assert.equal(mock.calls.length, count) // no implicit new session
    await api.Close()
})
test('API method surface covers every pinned firmware operation', () => {
    const source = fs.readFileSync('../main/api.cpp', 'utf8')
    const ecu = source.split('ECUServiceErrorCode callECU')[1].split('UDSResponse callUDS')[0]
    const uds = source.split('UDSResponse callUDS')[1].split('std::string path')[0]
    const names = text => new Set([...text.matchAll(/method == "(\w+)"/g)].map(m => m[1]))
    assert.deepEqual(new Set(ECU_METHODS), names(ecu))
    assert.deepEqual(new Set(UDS_METHODS), names(uds))
})

test('fetch receives the global receiver for browser-native methods', async () => {
    const receivers = []
    const api = new WiCANAPI({ fetchImpl: function (path) {
        receivers.push(this)
        assert.equal(this, globalThis)
        return Promise.resolve(response(path.endsWith('/api/open') ? { instanceId: 'bound-session' } : { ok: true }))
    } })
    await api.ready
    await api.ListInstances()
    await api.Close()
    assert.equal(receivers.length, 3)
})

test('raw TransferData and complete block streaming avoid hex/JSON bodies', async () => {
    const mock = mockFetch(), api = new WiCANAPI({ fetchImpl: mock.fetchImpl })
    await api.ready
    await api.uds.TransferData({ blockSequenceCounter: 7, data: new Uint8Array([0,128,255]) })
    assert.match(mock.calls.at(-1).path, /TransferData\?blockSequenceCounter=7$/)
    assert.equal(mock.calls.at(-1).headers['Content-Type'], 'application/octet-stream')
    assert.deepEqual(mock.calls.at(-1).body, new Uint8Array([0,128,255]))
    const block = new Uint8Array(0x20000).fill(0xa5)
    await api.FlashBlock({ blockId: 6, address: 0x40000, data: block })
    assert.match(mock.calls.at(-1).path, /flash\/block\?blockId=6&address=262144&length=131072$/)
    assert.equal(mock.calls.at(-1).body, block)
    const count = mock.calls.length
    mock.setFail({ status: 504, body: { ok: false, status: 'Timeout' } })
    await assert.rejects(api.FlashBlock({ blockId: 6, address: 0x40000, data: block }))
    assert.equal(mock.calls.length, count+1) // never replay an entire erase/program stream
    mock.setFail(null)
    await api.Close()
})

test('ECU errors retain the exact function, service and rejection code', async () => {
    const mock = mockFetch(), api = new WiCANAPI({ fetchImpl: mock.fetchImpl })
    await api.ready
    mock.setFail({ status: 422, body: { ok: false, errorCode: 3, requestService: 0xa5, negativeResponseCode: 0x11 } })
    await assert.rejects(api.EnableProgrammingMode(), error => {
        assert.match(error.message, /ecu\.EnableProgrammingMode/)
        assert.match(error.message, /service 0xa5/)
        assert.match(error.message, /NRC 0x11/)
        return error.errorCode === 3
    })
    mock.setFail(null); await api.Close()
})
