function ipv4(text) {
    if (!/^\d{1,3}(\.\d{1,3}){3}$/.test(text)) throw new Error('Enter a valid IPv4 address.')
    const octets = text.split('.').map(Number)
    if (octets.some(value => value > 255)) throw new Error('Enter a valid IPv4 address.')
    return octets.reduce((value, octet) => value * 256 + octet, 0) >>> 0
}
function host(ip) { return (ip >>> 24) > 0 && (ip >>> 24) !== 127 && (ip >>> 24) < 224 }
export function interfacePayload(interfaces) {
    const result = {}
    for (const key of ['flasher', 'efigenie']) {
        const value = interfaces[key]
        if (!value || !['dhcp', 'manual'].includes(value.mode) || typeof value.defaultGateway !== 'boolean') throw new Error('Invalid interface settings.')
        result[key] = { ...value, gateway: value.defaultGateway ? value.gateway : '' }
        if (value.mode !== 'manual') continue
        const ip = ipv4(value.ipAddress), mask = ipv4(value.subnetMask), inverse = (~mask) >>> 0
        if (!mask || (inverse & ((inverse + 1) >>> 0))) throw new Error('Subnet mask must be contiguous.')
        if (!host(ip) || (inverse > 1 && (!(ip & inverse) || ((ip & inverse) >>> 0) === inverse))) throw new Error('IP address must be a usable host address.')
        if (result[key].gateway) {
            const gateway = ipv4(result[key].gateway)
            if (!host(gateway) || gateway === ip || (gateway & mask) !== (ip & mask) || (inverse > 1 && (!(gateway & inverse) || ((gateway & inverse) >>> 0) === inverse))) throw new Error('Gateway must be a different host in the interface subnet.')
        }
        if (value.dns && !host(ipv4(value.dns))) throw new Error('Enter a valid DNS server.')
    }
    if (result.flasher.defaultGateway && result.efigenie.defaultGateway) throw new Error('Only one interface may use a default gateway.')
    if (result.flasher.mode === 'manual' && result.efigenie.mode === 'manual' && ipv4(result.flasher.ipAddress) === ipv4(result.efigenie.ipAddress)) throw new Error('Interfaces must have different IP addresses.')
    return result
}
export function wifiPayload(form, saved) {
    const result = { mode: form.mode, apSsid: form.apSsid, stationSsid: form.stationSsid }
    if (form.apOpen) result.apPassword = ''
    else if (form.apPassword) result.apPassword = form.apPassword
    else if (!saved.apPasswordSet) throw new Error('Enter an access point password or select Open access point.')
    if (form.stationOpen) result.stationPassword = ''
    else if (form.stationPassword) result.stationPassword = form.stationPassword
    else if (form.mode !== 'ap' && !saved.stationPasswordSet) throw new Error('Enter the network password or select Network has no password.')
    if (form.stationInterfaces) result.stationInterfaces = interfacePayload(form.stationInterfaces)
    return result
}
export function uploadURL(path) {
    const parts = path.replace(/^\//, '').split('/')
    if (parts.some(part => !part || part === '.' || part === '..') || path.includes('\\')) throw new Error('Enter a file path without . or .. components.')
    return '/upload/' + parts.map(encodeURIComponent).join('/')
}
export function initDeviceSettings(document, isBusy = () => false) {
    const el = id => document.getElementById(id)
    const panel = el('device-settings')
    let saved = null
    const message = (id, text, error = false) => { el(id).textContent = text; el(id).classList.toggle('error', error) }
    async function request(path, body) {
        const response = await fetch(path, body === undefined ? {} : { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) })
        const result = await response.json()
        if (!response.ok) throw new Error(result.error || `HTTP ${response.status}`)
        return result
    }
    function mode() {
        const value = el('wifi-mode').value
        el('wifi-ap-fields').hidden = value === 'station'
        el('wifi-station-fields').hidden = value === 'ap'
        el('station-ssid').required = value !== 'ap'
        el('station-only-note').hidden = value !== 'station'
        el('wifi-station-interface-fields').hidden = value === 'ap'
        el('wifi-station-interface-fields').disabled = value === 'ap'
        interfaceMode()
    }
    function interfaceMode() {
        for (const key of ['flasher', 'efigenie']) {
            const manual = el(`${key}-ip-mode`).value === 'manual'
            el(`${key}-ip-manual`).hidden = !manual; el(`${key}-ip-manual`).disabled = !manual
            el(`${key}-ip-gateway`).disabled = el('station-gateway-owner').value !== key
        }
    }
    function status(data) {
        message('wifi-connection', data.stationConnected ? `Connected to ${data.stationSsid}` : `Access point · ${data.apIp}`)
        for (const key of ['flasher', 'efigenie']) {
            const current = data.stationInterfaces[key].current
            el(`${key}-ip-current`).textContent = current.ipAddress === '0.0.0.0' ? `No address · ${current.dhcpState}` : `${current.ipAddress} · mask ${current.subnetMask} · gateway ${current.gateway}`
        }
    }
    async function files() {
        const result = await request('/api/files')
        el('device-files').replaceChildren(...result.files.map(file => {
            const row = document.createElement('li'), name = document.createElement('span'), size = document.createElement('span')
            name.textContent = file.path; size.textContent = `${file.size.toLocaleString()} B`; row.append(name, size); return row
        }))
    }
    panel.addEventListener('toggle', async () => {
        if (!panel.open || saved) return
        try {
            saved = await request('/api/wifi')
            el('wifi-mode').value = saved.mode; el('ap-ssid').value = saved.apSsid; el('station-ssid').value = saved.stationSsid
            el('ap-open').checked = !saved.apPasswordSet; el('station-open').checked = !saved.stationPasswordSet
            el('ap-password').disabled = el('ap-open').checked; el('station-password').disabled = el('station-open').checked
            for (const key of ['flasher', 'efigenie']) {
                const value = saved.stationInterfaces[key]
                el(`${key}-ip-mode`).value = value.mode; el(`${key}-ip-address`).value = value.ipAddress
                el(`${key}-ip-mask`).value = value.subnetMask; el(`${key}-ip-gateway`).value = value.gateway; el(`${key}-ip-dns`).value = value.dns
            }
            el('station-gateway-owner').value = ['flasher', 'efigenie'].find(key => saved.stationInterfaces[key].defaultGateway) || 'none'
            status(saved)
            mode(); await files()
        } catch (error) { saved = null; message('wifi-status', error.message, true) }
    })
    el('wifi-mode').addEventListener('change', mode)
    for (const key of ['flasher', 'efigenie']) el(`${key}-ip-mode`).addEventListener('change', interfaceMode)
    el('station-gateway-owner').addEventListener('change', interfaceMode)
    el('network-status-refresh').addEventListener('click', async () => {
        try { status(await request('/api/wifi')) } catch (error) { message('wifi-status', error.message, true) }
    })
    for (const name of ['ap', 'station']) el(`${name}-open`).addEventListener('change', () => { el(`${name}-password`).disabled = el(`${name}-open`).checked })
    el('wifi-form').addEventListener('submit', async event => {
        event.preventDefault()
        if (isBusy()) { message('wifi-status', 'Wait for the ECU operation to finish.', true); return }
        try {
            if (!saved) throw new Error('Load the current Wi-Fi settings first.')
            const data = wifiPayload({ mode: el('wifi-mode').value, apSsid: el('ap-ssid').value, stationSsid: el('station-ssid').value,
                apPassword: el('ap-password').value, stationPassword: el('station-password').value,
                apOpen: el('ap-open').checked, stationOpen: el('station-open').checked,
                stationInterfaces: Object.fromEntries(['flasher', 'efigenie'].map(key => [key, {
                    mode: el(`${key}-ip-mode`).value, ipAddress: el(`${key}-ip-address`).value.trim(), subnetMask: el(`${key}-ip-mask`).value.trim(),
                    gateway: el(`${key}-ip-gateway`).value.trim(), dns: el(`${key}-ip-dns`).value.trim(), defaultGateway: el('station-gateway-owner').value === key
                }])) }, saved)
            await request('/api/wifi', data)
            saved = { ...saved, ...data, apPasswordSet: !el('ap-open').checked, stationPasswordSet: !el('station-open').checked }
            el('ap-password').value = ''; el('station-password').value = ''
            message('wifi-status', 'Saved. Restart the device to apply these settings.')
        } catch (error) { message('wifi-status', error.message, true) }
    })
    el('device-restart').addEventListener('click', async () => {
        if (isBusy()) { message('wifi-status', 'Wait for the ECU operation to finish.', true); return }
        try { await request('/api/restart', {}); message('wifi-status', 'Restarting. Reconnect using the configured Wi-Fi mode.') }
        catch (error) { message('wifi-status', error.message, true) }
    })
    el('asset-file').addEventListener('change', () => { const file = el('asset-file').files[0]; if (file) el('asset-path').value = file.name })
    el('asset-upload-form').addEventListener('submit', async event => {
        event.preventDefault()
        if (isBusy()) { message('asset-status', 'Wait for the ECU operation to finish.', true); return }
        const button = event.currentTarget.querySelector('button'); button.disabled = true
        try {
            const file = el('asset-file').files[0]
            if (!file) throw new Error('Select a file to upload.')
            if (!file.size || file.size > 0x100000) throw new Error('Choose a nonempty file up to 1 MiB.')
            message('asset-status', `Uploading ${file.name}…`)
            const response = await fetch(uploadURL(el('asset-path').value), { method: 'POST', headers: { 'Content-Type': 'application/octet-stream' }, body: file })
            const result = await response.json()
            if (!response.ok) throw new Error(result.error || `HTTP ${response.status}`)
            message('asset-status', `Uploaded ${result.bytes.toLocaleString()} bytes.`); await files()
        } catch (error) { message('asset-status', error.message, true) }
        finally { button.disabled = false }
    })
}
