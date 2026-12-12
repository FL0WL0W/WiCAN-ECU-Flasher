const path = require('node:path')
const fs = require('node:fs')
const HtmlWebpackPlugin = require('html-webpack-plugin')
const MiniCssExtractPlugin = require('mini-css-extract-plugin')
const CompressionPlugin = require('compression-webpack-plugin')
const TerserPlugin = require('terser-webpack-plugin')
const zopfli = require('@gfx/zopfli')
const ReleaseAssetPlugin = require('./build/ReleaseAssetPlugin.cjs')

module.exports = async (env, argv) => {
    const mpc561Repo = 'https://github.com/FL0WL0W/KernelMPC561'
    const mpc5674fRepo = 'https://github.com/FL0WL0W/KernelMPC5674F'
    // Keep the two MPC5674F variants adjacent, followed by the MPC5566 image.
    const kernels = await Promise.all([
        ReleaseAssetPlugin.download(mpc5674fRepo, {
            assetName: 'Kernel-GPEC2A.bin', define: 'GPEC2A_KERNEL', maxSize: 0x10000,
            metadata: { loadAddress: 0x40010000, entryAddress: 0x40010000, initializesRamEcc: true }
        }),
        ReleaseAssetPlugin.download(mpc5674fRepo, {
            assetName: 'Kernel-E92.bin', define: 'E92_KERNEL', maxSize: 0x20000,
            metadata: { loadAddress: 0x40010000, entryAddress: 0x40010000, initializesRamEcc: true }
        }),
        ReleaseAssetPlugin.download('https://github.com/FL0WL0W/KernelMPC5566', {
            assetName: 'Kernel-E78.bin', define: 'E78_KERNEL', maxSize: 0xC000,
            metadata: { loadAddress: 0x40014000, entryAddress: 0x40014000, initializesRamEcc: true }
        }),
        ReleaseAssetPlugin.download(mpc561Repo, {
            assetName: 'Kernel-E38.bin', define: 'MPC561_KERNEL', maxSize: 0x20000,
            metadata: { loadAddress: 0x240000, entryAddress: 0x240000, ramSize: 0x20000, readOnly: false }
        }),
        ReleaseAssetPlugin.download(mpc561Repo, {
            assetName: 'Kernel-E67.bin', define: 'E67_KERNEL', maxSize: 0x20000,
            metadata: { loadAddress: 0x240000, entryAddress: 0x240000, ramSize: 0x20000, readOnly: false }
        })
    ])
    return {
        entry: path.resolve(__dirname, 'src/index.js'),
        output: { path: path.resolve(__dirname, 'dist'), filename: 'app.js', clean: true },
        devtool: false,
        optimization: {
            minimize: argv.mode === 'production',
            minimizer: [new TerserPlugin({ extractComments: false, terserOptions: { keep_classnames: true } })]
        },
        module: { rules: [
            { test: /vendor[\\/]JavascriptUI[\\/].*\.js$/, resolve: { fullySpecified: false } },
            { test: /\.css$/, use: [MiniCssExtractPlugin.loader, 'css-loader'] }
        ] },
        plugins: [
            new ReleaseAssetPlugin(kernels),
            new MiniCssExtractPlugin({ filename: 'app.css' }),
            new HtmlWebpackPlugin({ template: path.resolve(__dirname, 'src/index.html'), title: 'WiCAN ECU Flasher' }),
            ...(argv.mode === 'production' ? [
                { apply(compiler) {
                    compiler.hooks.beforeRun.tap('CleanGzipOutput', () => fs.rmSync(path.resolve(__dirname, 'distGZ'), { recursive: true, force: true }))
                } },
                new CompressionPlugin({
                    filename: '../distGZ/[path][base].gz',
                    algorithm(input, options, callback) { return zopfli.gzip(input, options, callback) },
                    compressionOptions: { numiterations: 15 },
                    test: /./, threshold: 0, minRatio: Infinity
                })
            ] : [])
        ],
        devServer: {
            port: 3000, host: '127.0.0.1', hot: true, compress: true,
            proxy: [{ context: ['/api', '/command'], target: process.env.WICAN_URL || 'http://192.168.80.1' }]
        }
    }
}
