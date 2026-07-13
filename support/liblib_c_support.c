/* Minimal libc stand-ins for newinstall.library.
 *
 * Deliberately separate from support/gcc8_c_support.c (the CLI's CRT0):
 * that file's _start() calls main(), which the library doesn't have --
 * a shared library is never run as a program, it's found via the Resident
 * tag in support/liblib_a_support.s and initialized by exec's
 * InitResident()/MakeLibrary(). Linking gcc8_c_support.c into the library
 * would fail (undefined reference to main()) for no benefit.
 */

__attribute__((optimize("no-tree-loop-distribute-patterns")))
void *memset(void *dest, int val, unsigned long len)
{
	unsigned char *ptr = (unsigned char *)dest;
	while (len-- > 0)
		*ptr++ = (unsigned char)val;
	return dest;
}

__attribute__((optimize("no-tree-loop-distribute-patterns")))
void *memcpy(void *dest, const void *src, unsigned long len)
{
	char *d = (char *)dest;
	const char *s = (const char *)src;
	while (len--)
		*d++ = *s++;
	return dest;
}

unsigned long strlen(const char *s)
{
	unsigned long t = 0;
	while (*s++)
		t++;
	return t;
}
