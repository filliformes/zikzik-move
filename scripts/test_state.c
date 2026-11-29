/* State round-trip test. Links against zikzik.c (x86).
 *  1. Non-default values on every page (enums set by NAME) survive
 *     get_param("state") -> fresh instance -> set_param("state") exactly.
 *  2. An AT preset followed by hand-tweaked depths restores the tweaks
 *     (at_preset is restored first, then the depths overwrite it).
 *  3. Garbage / empty state: no crash, Init kept.
 *  4. Too small a buffer: -1 rather than a truncated state; unknown key: -1.
 * Not shipped. */
#include <stdio.h>
#include <stdint.h>
#include <string.h>

typedef struct {
    uint32_t api_version;
    void* (*create_instance)(const char *, const char *);
    void  (*destroy_instance)(void *);
    void  (*on_midi)(void *, const uint8_t *, int, int);
    void  (*set_param)(void *, const char *, const char *);
    int   (*get_param)(void *, const char *, char *, int);
    int   (*get_error)(void *, char *, int);
    void  (*render_block)(void *, int16_t *, int);
} plugin_api_v2_t;
extern plugin_api_v2_t* move_plugin_init_v2(const void *);

static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static void render(plugin_api_v2_t *a, void *i, int blocks) { int16_t b[256]; while (blocks--) a->render_block(i, b, 128); }

int main(void) {
    plugin_api_v2_t *a = move_plugin_init_v2(0);
    static char s1[8192], s2[8192], init_state[8192];
    char v[128];
    static const char *SET[][2] = {
        {"a_model","Bowl"}, {"a_struct","0.7300"}, {"a_mat","0.9100"}, {"a_tune","-7"},
        {"b_model","Tube"}, {"b_mat","0.1200"}, {"b_pos","0.6600"}, {"b_tension","0.3300"},
        {"couple","0.4400"}, {"spread","0.8800"}, {"comp","0.5500"}, {"level","0.7700"},
        {"exc_mix","0.2200"}, {"exc_crackle","0.3100"}, {"vel_color","0.9000"},
        {"rev_mix","0.6000"}, {"filter","0.4200"}, {"dist_amt","0.5100"}, {"dist_type","Fold"},
        {"lim_ceil","0.8000"}, {"at_preset","Cello"}, {"at_bow","0.1100"},
    };
    void *A = a->create_instance("/tmp", "");
    for (unsigned k = 0; k < sizeof(SET) / sizeof(SET[0]); k++) a->set_param(A, SET[k][0], SET[k][1]);
    render(a, A, 20);
    int n1 = a->get_param(A, "state", s1, sizeof(s1));
    CHECK(n1 > 0, "get_param(state) returned %d", n1);

    void *B = a->create_instance("/tmp", "");
    a->set_param(B, "state", s1);
    render(a, B, 20);
    int n2 = a->get_param(B, "state", s2, sizeof(s2));
    CHECK(n2 == n1 && strcmp(s1, s2) == 0, "state does not round-trip:\n--- saved ---\n%s--- restored ---\n%s", s1, s2);
    a->get_param(B, "a_model", v, sizeof(v));   CHECK(strcmp(v, "Bowl") == 0, "a_model restored as '%s'", v);
    a->get_param(B, "dist_type", v, sizeof(v)); CHECK(strcmp(v, "Fold") == 0, "dist_type restored as '%s'", v);
    a->get_param(B, "at_bow", v, sizeof(v));    CHECK(strncmp(v, "0.11", 4) == 0, "AT depth tweak lost: at_bow = %s", v);

    void *C = a->create_instance("/tmp", "");
    a->get_param(C, "state", init_state, sizeof(init_state));
    a->set_param(C, "state", "");
    a->set_param(C, "state", "garbage\n====\na_model=\nnope=1\n{\"json\": 1}");
    render(a, C, 20);
    a->get_param(C, "state", s2, sizeof(s2));
    CHECK(strcmp(init_state, s2) == 0, "garbage state changed Init");

    /* Preset + tweaks: the saved sound must come back, not the factory preset,
     * even when the host echoes the preset name after restoring the state. */
    {
        void *P = a->create_instance("/tmp", "");
        a->set_param(P, "preset", "Bell"); render(a, P, 40);
        a->set_param(P, "a_decay", "0.3300"); a->set_param(P, "dist_type", "Crush");
        a->get_param(P, "state", s1, sizeof(s1));
        CHECK(strncmp(s1, "preset=Bell\n", 12) == 0, "state must start with the preset, got: %.30s", s1);
        void *Q = a->create_instance("/tmp", "");
        a->set_param(Q, "state", s1);
        a->set_param(Q, "preset", "Bell");          /* host echo */
        render(a, Q, 40);
        a->get_param(Q, "state", s2, sizeof(s2));
        CHECK(strcmp(s1, s2) == 0, "preset+tweaks lost on restore:\n--- saved ---\n%s--- restored ---\n%s", s1, s2);
        /* A random sound keeps its own level. */
        a->set_param(P, "rnd_sound", "trigger"); render(a, P, 40);
        a->get_param(P, "state", s1, sizeof(s1));
        void *R = a->create_instance("/tmp", "");
        a->set_param(R, "state", s1); render(a, R, 40);
        a->get_param(R, "state", s2, sizeof(s2));
        CHECK(strcmp(s1, s2) == 0, "random sound (with its makeup) did not round-trip");
        a->destroy_instance(P); a->destroy_instance(Q); a->destroy_instance(R);
    }

    CHECK(a->get_param(A, "state", v, 64) == -1, "small-buffer state read must return -1");
    CHECK(a->get_param(A, "no_such_key", v, sizeof(v)) == -1, "unknown key must return -1");

    a->destroy_instance(A); a->destroy_instance(B); a->destroy_instance(C);
    if (failures) { printf("%d FAILURE(S)\n", failures); return 1; }
    printf("all state round-trip tests passed (%d bytes)\n", n1);
    return 0;
}
