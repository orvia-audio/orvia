// Binary16 has ten fraction bits and five exponent bits. Expand the
// sign, normal, subnormal and exceptional cases with 32-bit operations.
fn orvia_half(bits: u32) -> f32 {
    let sign = (bits & 0x8000u) << 16u;
    let mag = bits & 0x7fffu;
    let normal = (mag << 13u) + (112u << 23u);
    let special = 0x7f800000u | ((mag & 0x3ffu) << 13u);
    let small = bitcast<u32>(f32(mag) * (1.0 / 16777216.0));
    let value = select(select(normal, special, mag >= 0x7c00u), small, mag < 1024u);
    return bitcast<f32>(sign | value);
}

fn orvia_half_pair(bits: u32) -> vec2<f32> {
    return vec2<f32>(orvia_half(bits), orvia_half(bits >> 16u));
}
