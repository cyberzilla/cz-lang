fn main() {
	mut a := []f64{len: 4096}
	mut b := []f64{len: 4096}
	mut c := []f64{len: 4096}
	for i := 0; i < 4096; i++ {
		a[i] = f64(i % 17) * 0.25 + 1.0
		b[i] = f64(i % 13) * 0.5 + 0.5
	}
	mut trace := 0.0
	for rep := 0; rep < 20; rep++ {
		for r := 0; r < 64; r++ {
			for k := 0; k < 64; k++ {
				aik := a[r * 64 + k]
				for col := 0; col < 64; col++ {
					c[r * 64 + col] += aik * b[k * 64 + col]
				}
			}
		}
		trace += c[0] + c[4095]
	}
	if trace <= 0.0 {
		exit(1)
	}
}
