export const PROFILES = Object.freeze({
    E38: Object.freeze({
        type: 'E38', imageSize: 0x200000, readAddress: 0x00000000, eccHoles: [],
        kernelAddress: 0x00240000, kernelMaxSize: 0x20000, kernelRamSize: 0x20000
    }),
    E78: Object.freeze({
        bamRamSize: 0x20000, bamBaudRate: 200000,
        type: 'E78', imageSize: 0x300000, kernelAddress: 0x40014000, kernelMaxSize: 0xC000,
        shadow: { address: 0x00FFFC00, length: 0x400, passwordOffset: 0x1D8 },
        eccHoles: [[0x3FE0, 0x20], [0x1FFE0, 0x20]]
    }),
    E92: Object.freeze({
        bamRamSize: 0x40000, bamTailSize: 16, bamBaudRate: 200000,
        type: 'E92', imageSize: 0x400000, kernelAddress: 0x40010000, kernelMaxSize: 0x20000,
        // MPC5674F Flash A shadow; BAM password at 0x00FFFDD8–0x00FFFDDF.
        shadow: { address: 0x00FFC000, length: 0x4000, passwordOffset: 0x3DD8 },
        eccHoles: [[0x1FFF8, 8], [0x2FFF8, 8]]
    })
})
export function validateImage(type, bytes) {
    const profile = PROFILES[type]
    if (!profile) throw new Error('Select E38, E78, or E92')
    if (profile.readOnly) throw new Error(`${type} supports firmware reads only; flashing is not available`)
    if (bytes.byteLength !== profile.imageSize)
        throw new Error(`${type} requires a full ${profile.imageSize / 0x100000} MiB .bin image (${profile.imageSize.toLocaleString('en-US')} bytes)`)
    return profile
}
