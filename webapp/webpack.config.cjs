const path = require('node:path')
const fs = require('node:fs')
const shared = require('./ECU-Flasher-GUI/webpack.config.cjs')

module.exports = (env, argv) => shared(env, argv, {
    entry: path.resolve(__dirname, 'src/platform.js'),
    outputRoot: __dirname,
    title: 'WiCAN ECU Flasher',
    brand: 'WiCAN',
    brandMark: 'W',
    html: fs.readFileSync(path.resolve(__dirname, 'src/device-settings.html'), 'utf8'),
    proxy: [{ context: ['/api', '/command', '/upload'], target: process.env.WICAN_URL || 'http://192.168.80.1' }]
})
