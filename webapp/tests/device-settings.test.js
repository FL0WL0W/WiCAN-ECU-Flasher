import test from 'node:test'
import assert from 'node:assert/strict'
import { wifiPayload, uploadURL } from '../src/device-settings.js'
test('Wi-Fi edits preserve unchanged passwords and explicitly clear open networks', () => {
    const form = { mode: 'ap_station', apSsid: 'WiCAN', stationSsid: 'Home', apPassword: '', stationPassword: '', apOpen: false, stationOpen: false }
    const saved = { apPasswordSet: true, stationPasswordSet: true }
    assert.deepEqual(wifiPayload(form, saved), { mode: 'ap_station', apSsid: 'WiCAN', stationSsid: 'Home' })
    assert.equal(wifiPayload({ ...form, apOpen: true }, saved).apPassword, '')
    assert.equal(wifiPayload({ ...form, stationPassword: 'newpassword' }, saved).stationPassword, 'newpassword')
    assert.throws(() => wifiPayload(form, { ...saved, stationPasswordSet: false }), /network password/)
    assert.throws(() => wifiPayload(form, { ...saved, apPasswordSet: false }), /access point password/)
})
test('upload paths retain directories while escaping filenames', () => {
    assert.equal(uploadURL('kernels/Kernel E38.bin.gz'), '/upload/kernels/Kernel%20E38.bin.gz')
    for (const path of ['../app.js','a/../app.js','a//b','a\\b','']) assert.throws(() => uploadURL(path))
})

test('independent interface subnets and one default gateway', async () => {
    const { interfacePayload } = await import('../src/device-settings.js')
    const flasher = { mode: 'manual', ipAddress: '192.168.10.20', subnetMask: '255.255.255.0', gateway: '192.168.10.1', dns: '8.8.8.8', defaultGateway: true }
    const efigenie = { mode: 'manual', ipAddress: '172.16.5.20', subnetMask: '255.255.255.0', gateway: '', dns: '', defaultGateway: false }
    assert.deepEqual(interfacePayload({ flasher, efigenie }), { flasher, efigenie })
    assert.throws(() => interfacePayload({ flasher, efigenie: { ...efigenie, defaultGateway: true } }), /Only one/)
    assert.throws(() => interfacePayload({ flasher, efigenie: { ...efigenie, ipAddress: flasher.ipAddress } }), /different IP/)
    for (const ipAddress of ['192.168.10.256', '192.168.10.0', '192.168.10.255', '0.0.0.0']) assert.throws(() => interfacePayload({ flasher: { ...flasher, ipAddress }, efigenie }))
    assert.throws(() => interfacePayload({ flasher: { ...flasher, gateway: '172.16.5.1' }, efigenie }), /Gateway/)
    assert.throws(() => interfacePayload({ flasher: { ...flasher, subnetMask: '255.0.255.0' }, efigenie }), /contiguous/)
    assert.equal(interfacePayload({ flasher: { ...flasher, defaultGateway: false }, efigenie }).flasher.gateway, '')
    assert.equal(interfacePayload({ flasher: { ...flasher, mode: 'dhcp' }, efigenie }).flasher.mode, 'dhcp')
})
