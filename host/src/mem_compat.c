/*
 * mem_compat.c — freestanding C 内存/字符串符号定义。
 *
 * Canopus 编译链开启 -ffreestanding -fno-builtin，链接后执行零外部符号校验；
 * qrcodegen 等第三方代码会引用 memcpy/memset/strlen，这里用 volatile 指针
 * 循环实现，防止编译器把循环重新识别成对自身的库函数调用。
 */
#include <stddef.h>

void *memcpy(void *dest, const void *src, size_t n)
{
    volatile unsigned char *d = (volatile unsigned char *)dest;
    volatile const unsigned char *s = (volatile const unsigned char *)src;
    while (n--) *d++ = *s++;
    return dest;
}

void *memmove(void *dest, const void *src, size_t n)
{
    volatile unsigned char *d = (volatile unsigned char *)dest;
    volatile const unsigned char *s = (volatile const unsigned char *)src;
    if (d == s || n == 0) return dest;
    if (d < s) {
        while (n--) *d++ = *s++;
    } else {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dest;
}

void *memset(void *dest, int c, size_t n)
{
    volatile unsigned char *d = (volatile unsigned char *)dest;
    while (n--) *d++ = (unsigned char)c;
    return dest;
}

int memcmp(const void *a, const void *b, size_t n)
{
    volatile const unsigned char *pa = (volatile const unsigned char *)a;
    volatile const unsigned char *pb = (volatile const unsigned char *)b;
    while (n--) {
        if (*pa != *pb) return (int)*pa - (int)*pb;
        pa++;
        pb++;
    }
    return 0;
}

size_t strlen(const char *s)
{
    volatile const char *p = s;
    size_t n = 0;
    while (p[n] != '\0') n++;
    return n;
}

char *strchr(const char *s, int c)
{
    char ch = (char)c;
    for (;;) {
        if (*s == ch) return (char *)s;
        if (*s == '\0') return (char *)0;
        s++;
    }
}
