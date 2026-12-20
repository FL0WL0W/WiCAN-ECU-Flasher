import test from 'node:test'
import assert from 'node:assert/strict'
import fs from 'node:fs'
import { ECU_METHODS, UDS_METHODS } from '../ECU-Flasher-GUI/src/api.js'

test('API method surface covers every pinned firmware operation', () => {
    const source = fs.readFileSync('../main/api.cpp', 'utf8')
    const ecu = source.split('ECUServiceErrorCode callECU')[1].split('UDSResponse callUDS')[0]
    const uds = source.split('UDSResponse callUDS')[1].split('std::string path')[0]
    const names = text => new Set([...text.matchAll(/method == "(\w+)"/g)].map(m => m[1]))
    assert.deepEqual(new Set(ECU_METHODS), names(ecu))
    assert.deepEqual(new Set(UDS_METHODS), names(uds))
})

test('WiCAN webpack build contains its device settings and excludes Web Serial/WASM assets', () => {
    const html = fs.readFileSync('dist/index.html', 'utf8')
    const js = fs.readFileSync('dist/app.js', 'utf8')
    assert.match(html, /id="device-settings"/)
    assert.ok(!fs.existsSync('dist/wasm'))
    assert.ok(!fs.existsSync('distGZ/wasm'))
    assert.doesNotMatch(js, /Web Serial is not supported|wasm\/ecu-service\.mjs|CANService_SLCAN/)
})
