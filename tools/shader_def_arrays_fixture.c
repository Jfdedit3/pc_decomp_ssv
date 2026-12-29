/* Host mock. The Python side streams the original bytecode, finished GLSL
 * and independently decoded DEF vectors. No game or GL driver is loaded. */
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

typedef unsigned GLuint;
typedef int GLint, GLsizei;
typedef float GLfloat;
typedef struct {
    int pixel;
    uint8_t *bytecode;
    uint32_t size;
    char *source;
} d3d_shader;

static GLuint program;
static GLint location;
static char name[96];
static float expected[256 * 4];
static unsigned count, uploads;
#define CHECK(test) do { if (!(test)) { \
    fprintf(stderr, "case %u line %d failed: %s\n", program, __LINE__, #test); \
    exit(1); } } while (0)

static GLint glGetUniformLocation(GLuint gl, const char *uniform)
{
    size_t n = strlen(name);
    CHECK(gl == program);
    CHECK(!strncmp(name, uniform, n));
    CHECK(!uniform[n] || !strcmp(uniform + n, "[0]"));
    return location;
}

static void glUniform4fv(GLint loc, GLsizei n, const GLfloat *data)
{
    CHECK(location >= 0 && loc == location);
    CHECK(count > 0 && n == (GLsizei)count && !uploads);
    CHECK(!memcmp(data, expected, count * 4 * sizeof(float)));
    ++uploads;
}

static void void_log(const char *text, ...) { (void)text; }
#include "d3d9_def_arrays.inc"

int main(void)
{
#ifdef _WIN32
    CHECK(_setmode(_fileno(stdin), _O_BINARY) != -1);
#endif
    uint32_t cases;
    CHECK(fread(&cases, sizeof cases, 1, stdin) == 1 && cases);
    for (program = 1; program <= cases; ++program) {
        uint32_t lens[3];
        d3d_shader shader = {0};
        CHECK(fread(lens, sizeof lens, 1, stdin) == 1);
        CHECK(fread(&location, sizeof location, 1, stdin) == 1);
        CHECK(fread(&count, sizeof count, 1, stdin) == 1);
        CHECK(lens[2] < sizeof name && count <= 256);
        shader.size = lens[0];
        shader.bytecode = malloc(shader.size);
        shader.source = malloc(lens[1] + 1);
        CHECK(shader.bytecode && shader.source);
        CHECK(fread(shader.bytecode, 1, lens[0], stdin) == lens[0]);
        CHECK(fread(shader.source, 1, lens[1], stdin) == lens[1]);
        CHECK(fread(name, 1, lens[2], stdin) == lens[2]);
        CHECK(fread(expected, 16, count, stdin) == count);
        shader.source[lens[1]] = name[lens[2]] = 0;
        uploads = 0;
        unsigned bound = d3d_bind_def_arrays(program, &shader);
        CHECK(bound == uploads && uploads == (unsigned)(count && location >= 0));
        free(shader.bytecode);
        free(shader.source);
    }
    CHECK(getchar() == EOF);
    return 0;
}
