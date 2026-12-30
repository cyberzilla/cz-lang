import crypto.sha256

fn main() {
	mut buf := []u8{len: 4096}
	for i := 0; i < 4096; i++ {
		buf[i] = u8((i * 31 + 17) & 0xFF)
	}
	mut acc := u32(0)
	for r := 0; r < 2000; r++ {
		buf[0] = u8(r & 0xFF)
		d := sha256.sum(buf)
		acc ^= u32(d[0])
	}
	if acc > 255 {
		exit(1)
	}
}
