// ******************************************************************
// *
// * proj : openLIBC
// *
// * desc : Totally Free LIC replacement
// *
// * file : log.c
// *
// * note : This LIBC is TOTALLY free - do what you like with it!!
// *
// ******************************************************************

// NEEDS WORK

#include <xlibc/math.h>

double log(double x)
{
    return (double)logf((float)x);
}

double log10(double x)
{
    return 4.3429448190325181667e-1 * log(x);
}
// This is a fast approximation
// we need to replace this by something better
// though this could be useful to keep around anyway
// because of its immense speed
float logf(float x)
{
    _Static_assert(sizeof(unsigned) == sizeof(float), "Expected a 32-bit float");
    unsigned bits = 0;
    __builtin_memcpy(&bits, &x, sizeof(bits));
    const int log_2 = (int)((bits >> 23u) & 255u) - 128;
    bits = (bits & ~(255u << 23u)) | (127u << 23u);
    __builtin_memcpy(&x, &bits, sizeof(x));
    return (x + (float)log_2) / 1.4427f;
}

float log10f(float x)
{
    return 4.3429448190325181667e-1f * logf(x);
}
