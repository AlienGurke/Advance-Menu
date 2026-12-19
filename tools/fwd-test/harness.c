// runs the forwarder patcher on the template on a PC; check.py then verifies the result
#include <stdio.h>
#include <stdlib.h>
#include "forwarder.h"
unsigned char *forwarder_template_bin;
unsigned int forwarder_template_bin_size;
int main(int argc, char **argv)
{
	FILE *f = fopen(argc > 1 ? argv[1] : "forwarder_template.cia", "rb");
	if(!f) return 2;
	fseek(f, 0, SEEK_END);
	forwarder_template_bin_size = (unsigned)ftell(f);
	fseek(f, 0, SEEK_SET);
	forwarder_template_bin = malloc(forwarder_template_bin_size);
	if(fread(forwarder_template_bin, 1, forwarder_template_bin_size, f) != forwarder_template_bin_size) return 2;
	fclose(f);
	u8 icon[48 * 48 * 4];
	for(int i = 0; i < 48 * 48 * 4; i++) icon[i] = (u8)i;
	static u8 banner[256 * 128 * 4];
	for(int i = 0; i < 256 * 128 * 4; i++) banner[i] = (u8)((i / 4) % 256 < 128 ? 0 : i * 7);
	u64 tid = 0;
	char err[200] = "";
	const bool ok = fwdInstall("sdmc:/roms/gba/Pokemon - Smaragd-Edition (Germany).gba", "Pok\xc3\xa9mon - Smaragd-Edition", icon, banner, &tid, err, sizeof(err));
	printf("ok=%d tid=%016llX %s\n", ok, (unsigned long long)tid, err);
	return ok ? 0 : 1;
}
