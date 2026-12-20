import HTTPAPI from '../ECU-Flasher-GUI/src/api.js'
import './device-settings.css'
import { initDeviceSettings } from './device-settings.js'
import WiCANDeviceAPI from './device-api.js'

// The firmware and development proxy both serve the ECU API at the page origin.
const apiEndpoint = window.location.origin
export class API extends HTTPAPI {
    constructor(options = {}) { super({ baseURL: apiEndpoint, ...options }) }
}
export const apiFactory = ({ baseURL, ...options }) => new API({ ...options, baseURL: baseURL || apiEndpoint })
export const initExtension = (document, isBusy) => initDeviceSettings(document, isBusy, new WiCANDeviceAPI(apiEndpoint))
window.WiCANAPI = API
export const supportsRecovery = true
