/* Transient host input only. Do not read the build tree or start a tool. */
#include "air_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static AirError read_witness(AirWitness *w, const AirStatement *s)
{
    AirFiles index;
    unsigned i;
    AirError e = air_match_plan(s, &w->graph, &index);
    if (e)
        return e;
    for (i = 0; i < 4; ++i)
        if (fread(w->blind[i].bytes, 1, 32, stdin) != 32)
            return AIR_LENGTH;
    for (i = 0; i < AIR_CACHE_SLOTS; ++i) {
        AirEntry *v = &w->cache[i];
        int byte = fgetc(stdin);
        if (byte == EOF)
            return AIR_LENGTH;
        if (byte > 1)
            return AIR_WITNESS;
        v->valid = byte;
        if (fread(v->snapshot.bytes, 1, 32, stdin) != 32 ||
            fread(v->binding.bytes, 1, 32, stdin) != 32)
            return AIR_LENGTH;
    }
    for (i = 0; i < index.files; ++i) {
        unsigned char le[4];
        AirFile *file = &w->file[i];
        if (fread(le, 1, 4, stdin) != 4)
            return AIR_LENGTH;
        file->n = zk_read(le);
        if (file->n > AIR_FILE_MAX || (s->options.mode == AIR_DIGEST && file->n != 32))
            return AIR_FILE;
        if (fread(file->bytes, 1, file->n, stdin) != file->n)
            return AIR_LENGTH;
    }
    if (fread(w->visits, 1, 4*index.jobs, stdin) != 4*index.jobs ||
        fgetc(stdin) != EOF || ferror(stdin))
        return AIR_LENGTH;
    return AIR_OK;
}

int air_prove_input(const BuildGraph *graph)
{
    AirStatement s;
    AirWitness w = {0};
    AirInitial first;
    AirProof proof;
    AirWork work;
    Digest root;
    AirError e = air_read_public(&s);
    int ok;
    w.graph = *graph;
    if (!e)
        e = read_witness(&w, &s);
    if (!e)
        e = air_prove(&s, &w, &first, &proof, &work);
    if (e)
        return air_refuse(e);
    air_hex(first.digest, &root);
    ok = fwrite(proof.data, 1, proof.n, stdout) == proof.n && !fflush(stdout);
    free(proof.data);
    return ok && fprintf(stderr, "%s\n", root.hex) == 65 && !fflush(stderr) ? 0 : 2;
}
