/* MojoShader emits indirectly addressed DEF registers as a separate
 * uniform array on GLES. These values live in the shader, not in the
 * device's mutable SetVertexShaderConstantF bank. Both glLinkProgram
 * and glProgramBinary reset the array to zero. In skinning loops that
 * drops all the influences selected through the array. */
static uint32_t d3d_def_word(const uint8_t *p)
{
    uint32_t word;
    memcpy(&word,p,sizeof word);
    return word;
}

static int d3d_def_values(const uint8_t *bytes, uint32_t size,
                          unsigned base, unsigned count, float *values)
{
    if (!bytes || size<8 || (size&3) || !count || base>=256 || count>256-base) return 0;
    uint32_t version=d3d_def_word(bytes);
    if (version!=0xfffe0300u && version!=0xfffe0200u) return 0;
    uint8_t filled[256]={0};
    unsigned found=0;
    for (uint32_t at=4;at<size;) {
        uint32_t token=d3d_def_word(bytes+at);
        unsigned op=token&0xffff;
        if (op==0xffff) return found==count;
        unsigned words=op==0xfffe ? (token>>16)&0x7fff : (token>>24)&15;
        at+=4;
        if (words>(size-at)/4) return 0;
        if (op==81) { /* D3DSIO_DEF: cN followed by four literal floats. */
            if (words!=5) return 0;
            uint32_t dst=d3d_def_word(bytes+at);
            unsigned reg=dst&0x7ff;
            if ((((dst>>28)&7)|((dst>>8)&24))!=2) return 0;
            if (reg>=base && reg-base<count) {
                unsigned i=reg-base;
                if (!filled[i]) { filled[i]=1; ++found; }
                memcpy(values+4*i,bytes+at+4,16);
            }
        }
        at+=4*words;
    }
    return 0;
}

static unsigned d3d_bind_def_arrays(GLuint program, const d3d_shader *shader)
{
    if (!shader || shader->pixel || !shader->source) return 0;
    const char prefix[]="uniform vec4 vs_const_array_";
    const char *p=shader->source;
    unsigned bound=0;
    while ((p=strstr(p,prefix))!=NULL) {
        p+=sizeof prefix-1;
        unsigned base,count,elements;
        int n=0;
        if (sscanf(p,"%3u_%3u[%3u];%n",&base,&count,&elements,&n)!=3 || !n ||
            !count || count!=elements || base>=256 || count>256-base) continue;
        char name[48];
        snprintf(name,sizeof name,"vs_const_array_%u_%u",base,count);
        int loc=glGetUniformLocation(program,name);
        if (loc<0) continue; /* Removed by the linker. */
        float values[256*4];
        if (!d3d_def_values(shader->bytecode,shader->size,base,count,values)) {
            void_log("[d3d9] incomplete DEF values for %s",name);
            continue;
        }
        glUniform4fv(loc,(int)count,values);
        ++bound;
    }
    return bound;
}
