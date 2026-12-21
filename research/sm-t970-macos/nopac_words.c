/*
 * The inner loop of nopac_cache.py: reads "offset length tag" lines, classifies every instruction word in those ranges of
 * FILE with nopac_isa.h, and prints per line the tag, the number of words, the number np_rewrite() cannot replace, and one
 * count per class. With --rewrite it also stores the replacements in FILE.
 */
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include "nopac_isa.h"

int main(int argc, char **argv)
{
	const int rewrite = argc == 3 && strcmp(argv[2], "--rewrite") == 0;
	struct stat st;
	unsigned long offset, length;
	char tag[1024];

	if (argc < 2) {
		for (int c = 0; c < NP_CLASSES; c++) puts(np_class_name[c]);
		return 0;
	}
	int fd = open(argv[1], rewrite ? O_RDWR : O_RDONLY);
	if (fd < 0 || fstat(fd, &st)) return perror(argv[1]), 1;
	uint8_t *file = mmap(0, (size_t)st.st_size, rewrite ? PROT_READ | PROT_WRITE : PROT_READ, MAP_SHARED, fd, 0);
	if (file == MAP_FAILED) return perror(argv[1]), 1;
	while (scanf("%lu %lu %1023s", &offset, &length, tag) == 3) {
		unsigned long count[NP_CLASSES] = { 0 }, left = 0;
		if (offset + length > (unsigned long)st.st_size) return fprintf(stderr, "%s: range outside the file\n", tag), 1;
		for (unsigned long at = offset; at + 4 <= offset + length; at += 4) {
			uint32_t w, r;
			memcpy(&w, file + at, 4);
			const enum np_class c = np_classify(w);
			count[c]++;
			if (c == NP_NATIVE) continue;
			if ((r = np_rewrite(w)) == 0) left++;
			else if (rewrite) memcpy(file + at, &r, 4);
		}
		printf("%s %lu %lu", tag, length / 4, left);
		for (int c = 0; c < NP_CLASSES; c++) printf(" %lu", count[c]);
		putchar('\n');
	}
	return 0;
}
