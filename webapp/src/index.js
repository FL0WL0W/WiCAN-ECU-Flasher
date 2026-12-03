import '@ungap/custom-elements'
import './ui-compat.js'
import UISelection from '../vendor/JavascriptUI/UISelection.js'
import UIButton from '../vendor/JavascriptUI/UIButton.js'
import '../vendor/JavascriptUI/UI.css'
import './styles.css'
import WiCANAPI from './api.js'
import { PROFILES, validateImage } from './profiles.js'
import { flashFirmware } from './flash.js'

const kernels = { E78: E78_KERNEL, E92: E92_KERNEL }
const el = id => document.getElementById(id)
let busy = false, backup = null
const select = new UISelection({ options: [{ name: 'E78', value: 'E78' }, { name: 'E92', value: 'E92' }], value: 'E78', selectHidden: true })
select.id = 'ecu-type'; select.setAttribute('role', 'combobox'); select.setAttribute('aria-labelledby', 'ecu-label')
select.setAttribute('aria-haspopup', 'listbox'); select.setAttribute('aria-expanded', 'false'); select.tabIndex = 0
select.contextMenu.setAttribute('role', 'listbox')
select.contextMenu.addEventListener('close', () => select.setAttribute('aria-expanded', 'false'))
select.selectedElement.addEventListener('click', () => { if (!busy) select.setAttribute('aria-expanded', 'true') })
select.addEventListener('keydown', event => {
    if (busy) return
    if (event.key === 'ArrowDown' || event.key === 'ArrowUp') {
        event.preventDefault(); select.value = select.value === 'E78' ? 'E92' : 'E78'
    } else if (event.key === 'Enter' || event.key === ' ') {
        event.preventDefault(); select.contextMenu.show(); select.setAttribute('aria-expanded', 'true')
    } else if (event.key === 'Escape') select.contextMenu.hide()
})
el('ecu-control').append(select)
function button(label, parent, onClick, className = '') {
    const control = new UIButton({ label })
    control.classList.add('action', ...className.split(' ').filter(Boolean))
    control.setAttribute('role', 'button'); control.tabIndex = 0
    control.addEventListener('click', () => { if (control.getAttribute('aria-disabled') !== 'true') onClick() })
    control.addEventListener('keydown', event => {
        if (event.key === 'Enter' || event.key === ' ') { event.preventDefault(); control.click() }
    })
    el(parent).append(control)
    return control
}
const browse = button('Browse files', 'browse-control', () => el('firmware-file').click(), 'secondary')
const flash = button('Flash firmware', 'flash-control', run, 'primary')
button('Download backup', 'backup-control', () => {
    if (!backup) return
    const url = URL.createObjectURL(new Blob([JSON.stringify(backup, null, 2)], { type: 'application/json' }))
    const a = document.createElement('a'); a.href = url
    a.download = `${backup.type}-shadow-${backup.savedAt.replace(/[:.]/g, '-')}.json`
    a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000)
}, 'secondary')
function disabled(button, value) { button.setAttribute('aria-disabled', String(value)); button.tabIndex = value ? -1 : 0 }
function update() {
    const type = select.value, profile = PROFILES[type], kernel = kernels[type], file = el('firmware-file').files[0]
    el('kernel-info').textContent = `Bundled kernel ${kernel.version} · ${kernel.size.toLocaleString()} bytes`
    el('file-size').textContent = file ? `${file.size.toLocaleString()} bytes · .bin` : `Full ${profile.imageSize / 0x100000} MiB binary · .bin`
    el('file-name').textContent = file?.name || 'Choose a firmware image'
    let valid = false
    try {
        if (file) {
            if (!/\.bin$/i.test(file.name)) throw new Error('Choose a .bin firmware image.')
            validateImage(type, { byteLength: file.size })
            valid = true
        }
        el('file-validation').textContent = valid ? `${type} image ready · ${profile.imageSize / 0x100000} MiB full firmware` : `Select a full ${type} image to continue.`
        el('file-validation').classList.remove('error')
    } catch (error) { el('file-validation').textContent = error.message; el('file-validation').classList.add('error') }
    disabled(flash, busy || !valid); disabled(browse, busy)
    el('firmware-file').disabled = busy
    select.inert = busy; select.tabIndex = busy ? -1 : 0
    select.setAttribute('aria-disabled', String(busy))
    if (busy) select.contextMenu.hide()
}
select.addEventListener('change', update)
el('firmware-file').addEventListener('change', update)
window.addEventListener('beforeunload', event => { if (busy) { event.preventDefault(); event.returnValue = '' } })
function showBackup(value) {
    backup = value
    el('backup-panel').hidden = false
    el('backup-description').textContent = `${value.type} · ${value.length.toLocaleString()} shadow bytes · ${new Date(value.savedAt).toLocaleString()}`
    el('shadow-password').textContent = value.password
    el('backup-state').textContent = 'Captured'
}
// Restore access to saved recovery data when the page is reloaded.
try {
    const saved = JSON.parse(localStorage.getItem('WiCAN.ShadowBackups') || '[]')
    if (saved.length) { showBackup(saved.at(-1)); el('backup-state').textContent = 'Saved' }
} catch { /* A flash attempt will report persistence errors before erasing. */ }
function progress({ message, progress }) {
    el('progress').value = progress
    el('percent').textContent = `${Math.round(progress * 100)}%`
    el('status').textContent = message
    const stage = progress < 0.14 ? 0 : progress < 0.17 ? 1 : progress < 0.92 ? 2 : 3
    for (const [index, step] of [...el('steps').children].entries()) {
        step.classList.toggle('active', index === stage)
        step.classList.toggle('done', index < stage || progress === 1)
    }
}
async function run() {
    if (busy || flash.getAttribute('aria-disabled') === 'true') return
    const file = el('firmware-file').files[0], type = select.value
    busy = true; update(); el('progress-panel').hidden = false
    el('status').classList.remove('error'); el('phase').textContent = 'Flashing'
    try {
        const image = new Uint8Array(await file.arrayBuffer())
        const result = await flashFirmware({ type, image, kernelMetadata: kernels[type], onProgress: progress, onBackup: showBackup })
        el('phase').textContent = 'Verified'
        el('backup-state').textContent = 'Saved'
        el('status').textContent += ` ${result.writtenBlocks} blocks written, ${result.skippedBlocks} unchanged.`
    } catch (error) {
        el('phase').textContent = 'Stopped'
        el('status').textContent = `Flash stopped: ${error.message}`
        el('status').classList.add('error')
    } finally { busy = false; update() }
}
update()
// Complete API client available for browser integrations and diagnostics.
window.WiCANAPI = WiCANAPI
