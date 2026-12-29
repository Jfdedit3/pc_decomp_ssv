/* A body, an intact flying piece, and a face which still joins them. No
 * assumption about the number of draws, the camera or the phone's aspect. */
static int test_debris(void)
{
    typedef struct { float pos[3], tc[3][4]; } vertex;
    vertex v[6]={0};
    uint16_t ix[10]={123, 2,3,4, 5,6,7, 4,5,3};
    uint32_t wide[9]={0,1,2, 3,4,5, 2,3,1}, remap[9]={8,9,10, 5,6,7, 10,5,9};
    d3d_buffer vb={{0},sizeof v,(uintptr_t)v,0,0}, ib={{0},sizeof ix,(uintptr_t)ix,0,101};
    d3d_decl decl={{0,0,2,0,0,0},{{0,12,3,0,5,0},{0,28,3,0,5,1},{0,44,3,0,5,2}},3};
    device.st.streams[0]=&vb;
    device.st.stream_stride[0]=sizeof(vertex);
    device.st.decl=&decl; device.st.indices=&ib;
    t.width=6;
    palette_entry *p=palette_find(&t,1);
    CHECK(p);
    /* All three points used by each vertex belong to its own panel. */
    device.st.textures[18]=&t;
    device.st.vs_f[48][0]=1.f/6; device.st.vs_f[48][1]=.5f/6;
    const float points[24]={1,0,0,1, 0,1,0,1, 0,0,0,1, 31,0,0,0, 30,1,0,0, 30,0,0,0};
    memcpy(image,points,sizeof points);
    upload(p,1); d3d_palette_draw(&t,18,packed);
    for(unsigned i=0;i<6;i++) v[i].pos[i%3]=.25f;
    for(unsigned n=0;n<sizeof deform_inputs/sizeof deform_inputs[0];++n) {
        const palette_input *in=deform_inputs+n;
        unsigned tc=in->usage_index;
        for(unsigned i=0;i<6;i++) {
            unsigned group=i<3?0:3;
            memset(v[i].tc,0,sizeof v[i].tc);
            v[i].tc[tc][3]=(float)group;
            v[i].tc[tc+1][0]=(float)group+1; v[i].tc[tc+1][1]=(float)group+2;
        }
        const uint16_t *fixed=d3d_debris_indices(&device,in->key,4,(uint32_t)-2,1,9,0,5,NULL);
        CHECK(fixed && !memcmp(fixed,ix+1,12) && fixed[6]==4 && fixed[7]==4 && fixed[8]==3);
        CHECK(ix[8]==5 && !memcmp(image,points,sizeof points));
    }
    uint64_t key=deform_inputs[sizeof deform_inputs/sizeof deform_inputs[0]-1].key;
    const uint32_t *s=d3d_debris_indices(&device,key,4,(uint32_t)-2,1,9,0,5,remap);
    CHECK(s && !memcmp(s,remap,24) && s[6]==10 && s[7]==10 && s[8]==9 && remap[7]==5);
    ib.rt_shadow=(uintptr_t)wide; ib.format=102; ib.size=sizeof wide;
    const uint32_t *z=d3d_debris_indices(&device,key,4,0,0,9,0,5,NULL);
    CHECK(z && !memcmp(z,wide,24) && z[7]==2 && wide[7]==3);
    CHECK(!d3d_debris_indices(&device,key,4,0,0,6,0,5,NULL));
    CHECK(!d3d_debris_indices(&device,key,4,0,0,9,0,4,NULL));
    CHECK(!d3d_debris_indices(&device,key,4,0,0,9,0,6,NULL));
    CHECK(!d3d_debris_indices(&device,key,4,0,1,9,0,5,NULL));
    CHECK(!d3d_debris_indices(&device,0,4,0,0,9,0,5,NULL));
    CHECK(!d3d_debris_indices(&device,key,4,0,0,8,0,5,NULL));
    vb.rt_locks=1; CHECK(!d3d_debris_indices(&device,key,4,0,0,9,0,5,NULL)); vb.rt_locks=0;
    for(int i=3;i<6;i++) image[4*i]-=27;
    upload(p,2);
    CHECK(!d3d_debris_indices(&device,key,4,0,0,9,0,5,NULL));
    /* Replace the texture with two rigid transforms. Check lighting, depth
     * and material variants, including those reading the second UV lane. */
    palette_drop(&t); device.st.textures[18]=NULL; device.st.textures[16]=&t;
    p=palette_find(&t,1); CHECK(p);
    memcpy(image,ident,sizeof ident); memcpy(image+12,ident,sizeof ident);
    image[15]=30;
    float c40[3]={3.f/6,.5f/6,1.f/6};
    memcpy(device.st.vs_f[40],c40,sizeof c40);
    upload(p,3); d3d_palette_draw(&t,16,c40);
    const palette_input *captured=palette_input_find(UINT64_C(0x589a931c98035b6b));
    CHECK(captured && captured->input_register==1 && !captured->usage_index && !captured->component);
    unsigned seen[5]={0};
    for(unsigned n=0;n<sizeof palette_inputs/sizeof palette_inputs[0];++n) {
        const palette_input *in=palette_inputs+n;
        CHECK(in->influences>=1 && in->influences<=4 && in->usage_index<3);
        ++seen[in->influences];
        for(unsigned i=0;i<6;i++) {
            memset(v[i].tc,0,sizeof v[i].tc);
            if (in->influences==1) {
                v[i].tc[in->usage_index][in->component]=i<3?0.f:1.f;
            } else {
                /* The first sampled index is identical on both panels.
                 * The weights, including the last lane, separate them. */
                CHECK(in->usage_index);
                unsigned last=in->influences-1;
                v[i].tc[in->usage_index][last]=1.f;
                v[i].tc[in->usage_index-1][0]=i<3?.875f:.125f;
                v[i].tc[in->usage_index-1][last]=1.f-v[i].tc[in->usage_index-1][0];
            }
        }
        z=d3d_debris_indices(&device,in->key,3,0,0,9,0,5,NULL);
        CHECK(z && !memcmp(z,wide,24) && z[7]==2 && wide[7]==3);
        if (in->influences>1) {
            for(unsigned i=0;i<6;++i) {
                v[i].tc[in->usage_index-1][0]=.5f;
                v[i].tc[in->usage_index-1][in->influences-1]=.5f;
            }
            CHECK(!d3d_debris_indices(&device,in->key,3,0,0,9,0,5,NULL));
            v[0].tc[in->usage_index][in->influences-1]=2;
            CHECK(!d3d_debris_indices(&device,in->key,3,0,0,9,0,5,NULL));
        }
    }
    CHECK(seen[1] && seen[2] && seen[3] && seen[4]);
    const palette_input *pixel=palette_input_find(UINT64_C(0x77cf89cc512c4c99));
    CHECK(pixel && pixel->influences==2 && pixel->usage_index==1);
    key=UINT64_C(0x944a4b7b707c405e);
    pixel=palette_input_find(key);
    CHECK(pixel && pixel->influences==1 && pixel->usage_index==0 && pixel->component==0);
    for(unsigned i=0;i<6;i++) {
        memset(v[i].tc,0,sizeof v[i].tc);
        v[i].tc[0][0]=i<3?0.f:1.f;
    }
    /* Long faces on intact large scenery must be preserved. */
    for(unsigned i=3;i<6;i++) v[i].pos[0]+=20;
    CHECK(!d3d_debris_indices(&device,key,1,0,0,9,0,5,NULL));
    image[3]=30; upload(p,4);
    CHECK(!d3d_debris_indices(&device,key,1,0,0,9,0,5,NULL));
    /* A hinge can rotate around the origin with zero translation. Adjacent
     * tips 5 units from the pivot move 10 units apart. Only the connecting
     * face should disappear, never the two intact panels. */
    memcpy(image,ident,sizeof ident); memcpy(image+12,ident,sizeof ident);
    for(unsigned i=0;i<6;i++) {
        v[i].pos[0]=5.f+(i%3==1 ? .25f:0);
        v[i].pos[1]=i%3==2 ? .25f:0;
        v[i].pos[2]=i<3?0:.1f;
    }
    upload(p,5);
    CHECK(!d3d_debris_indices(&device,key,1,0,0,9,0,5,NULL));
    image[12]=image[17]=-1.f;
    upload(p,6);
    z=d3d_debris_indices(&device,key,1,0,0,9,0,5,NULL);
    CHECK(z && !memcmp(z,wide,24) && z[6]==2 && z[7]==2 && z[8]==1 && wide[7]==3);
    image[0]=image[5]=-1.f; /* Same rotation on both pieces: keep the seam. */
    upload(p,7);
    CHECK(!d3d_debris_indices(&device,key,1,0,0,9,0,5,NULL));
    /* Captured matrix 7 of palette 322F880FCF3F6C28. The edge below is
     * synthetic: its length changes from 0.1 to 9.877 with |t| < 0.25. */
    const float rotating[12]={.01938878f,-.162331745f,.986545742f,-.206711739f,
        .289351553f,-.943594396f,-.160951003f,.131349117f,
        .957026482f,.288579196f,.02867581f,-.018272748f};
    memcpy(image,ident,sizeof ident); memcpy(image+12,rotating,sizeof rotating);
    for(unsigned i=0;i<6;i++) {
        v[i].pos[0]=(i==0 || i==4) ? .15f:0;
        v[i].pos[1]=i<3?-5.f:-4.9f;
        v[i].pos[2]=(i==1 || i==5) ? .15f:0;
    }
    upload(p,8);
    z=d3d_debris_indices(&device,key,3,0,0,9,0,5,NULL);
    CHECK(z && !memcmp(z,wide,24) && z[7]==2 && wide[7]==3);
    CHECK(!d3d_debris_indices(&device,UINT64_C(0x1234),3,0,0,9,0,5,NULL));
    CHECK(debris_stats[0].unknown_shader==1 && debris_stats[0].first_unknown==UINT64_C(0x1234));
    CHECK(debris_stats[0].changed>=2 && debris_stats[0].at_rest>=2);
    CHECK(debris_stats[1].bad_vertex && debris_stats[1].unsupported_layout);
    for (unsigned i=0;i<2;++i) {
        const debris_counts *s=debris_stats+i;
        CHECK(s->draws==s->no_pose+s->at_rest+s->skipped_buffer+s->unknown_shader+
              s->unsupported_layout+s->bad_vertex+s->scanned);
        CHECK(s->scanned>=s->changed && s->changed<=s->cut);
    }
    d3d_palette_present(600);
    CHECK(!debris_stats[0].draws && !debris_stats[1].draws);
    palette_drop(&t);
    printf("PASS: 69 vehicle shaders, %u/%u/%u/%u shaders with 1/2/3/4 influences, 16/32-bit and sparse indices\n",
           seen[1],seen[2],seen[3],seen[4]);
    return 0;
}
