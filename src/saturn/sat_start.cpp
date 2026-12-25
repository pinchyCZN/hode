/*
 * From crt0.s to satMain(): static constructors first, which the
 * engine's statics need (docs/saturn_boot.txt 4).
 */

typedef void (*SatCtor)();

extern "C" {
extern SatCtor __init_array_start[], __init_array_end[];
void satMain();

void satStart() {
	for (SatCtor *p = __init_array_start; p < __init_array_end; ++p) {
		(*p)();
	}
	satMain();
}
}
