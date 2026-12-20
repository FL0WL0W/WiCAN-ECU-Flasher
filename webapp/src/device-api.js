export function uploadURL(path) {
    const parts = path.replace(/^\//, '').split('/')
    if (parts.some(part => !part || part === '.' || part === '..') || path.includes('\\')) throw new Error('Enter a file path without . or .. components.')
    return '/upload/' + parts.map(encodeURIComponent).join('/')
}

export default class WiCANDeviceAPI {
    constructor(baseURL = '') { this.baseURL = baseURL.replace(/\/$/, '') }
    async #request(path, body) {
        const response = await fetch(this.baseURL + path, body === undefined ? {} : { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: JSON.stringify(body) })
        const result = await response.json()
        if (!response.ok) throw new Error(result.error || `HTTP ${response.status}`)
        return result
    }
    getWifiSettings() { return this.#request('/api/wifi') }
    saveWifiSettings(settings) { return this.#request('/api/wifi', settings) }
    restart() { return this.#request('/api/restart', {}) }
    listFiles() { return this.#request('/api/files') }
    async upload(path, file) {
        const response = await fetch(this.baseURL + uploadURL(path), { method: 'POST', headers: { 'Content-Type': 'application/octet-stream' }, body: file })
        const result = await response.json()
        if (!response.ok) throw new Error(result.error || `HTTP ${response.status}`)
        return result
    }
}
