#include "formats/rv_formats.h"
#include "common/rv_math.h"
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    const char *p;
    const char *end;
} rv_tok_t;

static void rv_strcopy(char *dst, size_t dst_sz, const char *src) {
    if (!dst || dst_sz == 0) return;
    size_t len = strlen(src);
    if (len >= dst_sz) len = dst_sz - 1u;
    memcpy(dst, src, len);
    dst[len] = '\0';
}

static int rv_strcasecmp(const char *a, const char *b) {
    while (*a && *b) {
        int ca = toupper((unsigned char)*a++);
        int cb = toupper((unsigned char)*b++);
        if (ca != cb) return ca - cb;
    }
    return toupper((unsigned char)*a) - toupper((unsigned char)*b);
}

static bool next_token(rv_tok_t *t, char *out, size_t out_sz) {
    while (t->p < t->end) {
        char c = *t->p;
        if (c == ';') {
            while (t->p < t->end && *t->p != '\n') t->p++;
            continue;
        }
        if (isspace((unsigned char)c) || c == ',') {
            t->p++;
            continue;
        }
        break;
    }
    if (t->p >= t->end) {
        out[0] = '\0';
        return false;
    }

    char c = *t->p;
    if (c == '{' || c == '}') {
        out[0] = c;
        out[1] = '\0';
        t->p++;
        return true;
    }

    if (c == '"' || c == '\'') {
        char quote = c;
        t->p++;
        size_t n = 0;
        while (t->p < t->end && *t->p != quote && *t->p != '\n' && *t->p != '\r') {
            if (n + 1 < out_sz) out[n++] = *t->p;
            t->p++;
        }
        if (t->p < t->end && *t->p == quote) t->p++;
        out[n] = '\0';
        return true;
    }

    size_t n = 0;
    while (t->p < t->end) {
        char ch = *t->p;
        if (isspace((unsigned char)ch) || ch == ',' || ch == ';' || ch == '{' || ch == '}') {
            break;
        }
        if (n + 1 < out_sz) out[n++] = ch;
        t->p++;
    }
    out[n] = '\0';
    return true;
}

static float next_float(rv_tok_t *t) {
    char buf[64];
    if (!next_token(t, buf, sizeof(buf))) return 0.0f;
    return strtof(buf, NULL);
}

static int next_int(rv_tok_t *t) {
    char buf[64];
    if (!next_token(t, buf, sizeof(buf))) return 0;
    return atoi(buf);
}

static bool next_bool(rv_tok_t *t) {
    char buf[64];
    if (!next_token(t, buf, sizeof(buf))) return false;
    return rv_strcasecmp(buf, "TRUE") == 0 || strcmp(buf, "1") == 0;
}

static rv_vec3_t next_vec3(rv_tok_t *t) {
    rv_vec3_t v;
    v.x = next_float(t);
    v.y = next_float(t);
    v.z = next_float(t);
    return v;
}

static void skip_block(rv_tok_t *t) {
    char tok[64];
    int depth = 1;
    while (depth > 0 && next_token(t, tok, sizeof(tok))) {
        if (tok[0] == '{' && tok[1] == '\0') depth++;
        else if (tok[0] == '}' && tok[1] == '\0') depth--;
    }
}

bool rv_parse_car_params(const char *text, size_t size, rv_car_params_t *out) {
    if (!text || !out || size == 0) return false;
    memset(out, 0, sizeof(*out));

    /* Sensible defaults */
    rv_strcopy(out->name, sizeof(out->name), "RC CAR");
    out->top_speed     = 33.0f;
    out->acc           = 5.5f;
    out->steer_rate    = 3.0f;
    out->steer_mod     = 0.4f;
    out->engine_rate   = 4.5f;
    out->downforce_mod = 2.0f;
    out->mass          = 1.2f;
    out->inertia.x     = 1200.0f;
    out->inertia.y     = 1400.0f;
    out->inertia.z     = 400.0f;
    out->hardness      = 0.0f;
    out->ang_res       = 0.001f;
    out->res_mod       = 25.0f;
    out->car_class     = 0;
    out->rating        = 1;
    out->under_thresh  = 300.0f;
    out->under_range   = 1500.0f;
    out->under_front   = 1400.0f;
    out->under_rear    = 1400.0f;
    out->under_max     = 0.55f;
    out->over_max      = 0.65f;
    out->spinner_model = -1;
    out->spinner_axis  = rv_v3(0.0f, 1.0f, 0.0f);
    out->aerial_sec_model = -1;
    out->aerial_top_model = -1;
    out->aerial_dir       = rv_v3(0.0f, -1.0f, 0.0f);
    out->aerial_length    = 18.0f;
    out->aerial_stiffness = 2000.0f;
    out->aerial_damping   = 5.5f;
    for (int i = 0; i < 4; ++i) {
        out->spring_model[i]       = -1;
        out->spring_length[i]      = 12.0f;
        out->spring_stiffness[i]   = 500.0f;
        out->spring_damping[i]     = 10.0f;
        out->spring_restitution[i] = -0.85f;
        out->pin_model[i]          = -1;
        out->axle_model[i]         = -1;
        out->wheels[i].skid_width    = 10.0f;
        out->wheels[i].axle_friction = 0.02f;
    }

    rv_tok_t tok = { text, text + size };
    char key[96];
    char val[96];

    while (next_token(&tok, key, sizeof(key))) {
        if (rv_strcasecmp(key, "Name") == 0) {
            if (next_token(&tok, val, sizeof(val))) {
                rv_strcopy(out->name, sizeof(out->name), val);
            }
        } else if (rv_strcasecmp(key, "MODEL") == 0) {
            int idx = next_int(&tok);
            if (next_token(&tok, val, sizeof(val))) {
                if (idx >= 0 && idx < 19) {
                    rv_strcopy(out->models[idx], sizeof(out->models[idx]), val);
                }
            }
        } else if (rv_strcasecmp(key, "TPAGE") == 0) {
            if (next_token(&tok, val, sizeof(val))) {
                rv_strcopy(out->tpage_path, sizeof(out->tpage_path), val);
            }
        } else if (rv_strcasecmp(key, "Class") == 0) {
            out->car_class = next_int(&tok);
        } else if (rv_strcasecmp(key, "Rating") == 0) {
            out->rating = next_int(&tok);
        } else if (rv_strcasecmp(key, "TopEnd") == 0) {
            out->top_end = next_float(&tok);
        } else if (rv_strcasecmp(key, "Acc") == 0) {
            out->acc = next_float(&tok);
        } else if (rv_strcasecmp(key, "Trans") == 0) {
            out->trans = next_int(&tok);
        } else if (rv_strcasecmp(key, "TopSpeed") == 0) {
            out->top_speed = next_float(&tok);
        } else if (rv_strcasecmp(key, "SteerRate") == 0) {
            out->steer_rate = next_float(&tok);
        } else if (rv_strcasecmp(key, "SteerMod") == 0) {
            out->steer_mod = next_float(&tok);
        } else if (rv_strcasecmp(key, "EngineRate") == 0) {
            out->engine_rate = next_float(&tok);
        } else if (rv_strcasecmp(key, "DownForceMod") == 0) {
            out->downforce_mod = next_float(&tok);
        } else if (rv_strcasecmp(key, "CoM") == 0) {
            out->com = next_vec3(&tok);
        } else if (rv_strcasecmp(key, "BODY") == 0) {
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                while (next_token(&tok, val, sizeof(val))) {
                    if (val[0] == '}') break;
                    if (rv_strcasecmp(val, "Mass") == 0) out->mass = next_float(&tok);
                    else if (rv_strcasecmp(val, "Inertia") == 0) {
                        /* 3x3 inertia tensor (9 floats); extract diagonal (Ix, Iy, Iz) */
                        float m00 = next_float(&tok); (void)next_float(&tok); (void)next_float(&tok);
                        (void)next_float(&tok); float m11 = next_float(&tok); (void)next_float(&tok);
                        (void)next_float(&tok); (void)next_float(&tok); float m22 = next_float(&tok);
                        if (m00 > 10.0f) out->inertia.x = m00;
                        if (m11 > 10.0f) out->inertia.y = m11;
                        if (m22 > 10.0f) out->inertia.z = m22;
                    }
                    else if (rv_strcasecmp(val, "Hardness") == 0) out->hardness = next_float(&tok);
                    else if (rv_strcasecmp(val, "Grip") == 0) out->body_grip = next_float(&tok);
                    else if (rv_strcasecmp(val, "Resistance") == 0) out->resistance = next_float(&tok);
                    else if (rv_strcasecmp(val, "AngRes") == 0) out->ang_res = next_float(&tok);
                    else if (rv_strcasecmp(val, "ResMod") == 0) out->res_mod = next_float(&tok);
                }
            }
        } else if (rv_strcasecmp(key, "WHEEL") == 0) {
            int widx = next_int(&tok);
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                if (widx >= 0 && widx < 4) {
                    rv_wheel_param_t *w = &out->wheels[widx];
                    while (next_token(&tok, val, sizeof(val))) {
                        if (val[0] == '}') break;
                        if (rv_strcasecmp(val, "ModelNum") == 0) w->model_num = next_int(&tok);
                        else if (rv_strcasecmp(val, "Offset1") == 0) w->offset1 = next_vec3(&tok);
                        else if (rv_strcasecmp(val, "Offset2") == 0) w->offset2 = next_vec3(&tok);
                        else if (rv_strcasecmp(val, "IsPresent") == 0) w->is_present = next_bool(&tok);
                        else if (rv_strcasecmp(val, "IsPowered") == 0) w->is_powered = next_bool(&tok);
                        else if (rv_strcasecmp(val, "IsTurnable") == 0) w->is_turnable = next_bool(&tok);
                        else if (rv_strcasecmp(val, "SteerRatio") == 0) w->steer_ratio = next_float(&tok);
                        else if (rv_strcasecmp(val, "EngineRatio") == 0) w->engine_ratio = next_float(&tok);
                        else if (rv_strcasecmp(val, "Radius") == 0) w->radius = next_float(&tok);
                        else if (rv_strcasecmp(val, "Mass") == 0) w->mass = next_float(&tok);
                        else if (rv_strcasecmp(val, "MaxPos") == 0) w->max_pos = next_float(&tok);
                        else if (rv_strcasecmp(val, "SkidWidth") == 0) w->skid_width = next_float(&tok);
                        else if (rv_strcasecmp(val, "ToeIn") == 0) w->toe_in = next_float(&tok);
                        else if (rv_strcasecmp(val, "AxleFriction") == 0) w->axle_friction = next_float(&tok);
                        else if (rv_strcasecmp(val, "Grip") == 0) w->grip = next_float(&tok);
                        else if (rv_strcasecmp(val, "StaticFriction") == 0) w->static_friction = next_float(&tok);
                        else if (rv_strcasecmp(val, "KineticFriction") == 0) w->kinetic_friction = next_float(&tok);
                    }
                } else {
                    skip_block(&tok);
                }
            }
        } else if (rv_strcasecmp(key, "SPRING") == 0) {
            int sidx = next_int(&tok);
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                if (sidx >= 0 && sidx < 4) {
                    while (next_token(&tok, val, sizeof(val))) {
                        if (val[0] == '}') break;
                        if (rv_strcasecmp(val, "ModelNum") == 0) out->spring_model[sidx] = next_int(&tok);
                        else if (rv_strcasecmp(val, "Offset") == 0) out->spring_offset[sidx] = next_vec3(&tok);
                        else if (rv_strcasecmp(val, "Length") == 0) out->spring_length[sidx] = next_float(&tok);
                        else if (rv_strcasecmp(val, "Stiffness") == 0) out->spring_stiffness[sidx] = next_float(&tok);
                        else if (rv_strcasecmp(val, "Damping") == 0) out->spring_damping[sidx] = next_float(&tok);
                        else if (rv_strcasecmp(val, "Restitution") == 0) out->spring_restitution[sidx] = next_float(&tok);
                    }
                } else {
                    skip_block(&tok);
                }
            }
        } else if (rv_strcasecmp(key, "PIN") == 0) {
            int pidx = next_int(&tok);
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                if (pidx >= 0 && pidx < 4) {
                    while (next_token(&tok, val, sizeof(val))) {
                        if (val[0] == '}') break;
                        if (rv_strcasecmp(val, "ModelNum") == 0) out->pin_model[pidx] = next_int(&tok);
                        else if (rv_strcasecmp(val, "Offset") == 0) out->pin_offset[pidx] = next_vec3(&tok);
                        else if (rv_strcasecmp(val, "Length") == 0) out->pin_length[pidx] = next_float(&tok);
                    }
                } else {
                    skip_block(&tok);
                }
            }
        } else if (rv_strcasecmp(key, "AXLE") == 0) {
            int aidx = next_int(&tok);
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                if (aidx >= 0 && aidx < 4) {
                    while (next_token(&tok, val, sizeof(val))) {
                        if (val[0] == '}') break;
                        if (rv_strcasecmp(val, "ModelNum") == 0) out->axle_model[aidx] = next_int(&tok);
                        else if (rv_strcasecmp(val, "Offset") == 0) out->axle_offset[aidx] = next_vec3(&tok);
                        else if (rv_strcasecmp(val, "Length") == 0) out->axle_length[aidx] = next_float(&tok);
                    }
                } else {
                    skip_block(&tok);
                }
            }
        } else if (rv_strcasecmp(key, "SPINNER") == 0) {
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                while (next_token(&tok, val, sizeof(val))) {
                    if (val[0] == '}') break;
                    if (rv_strcasecmp(val, "ModelNum") == 0) out->spinner_model = next_int(&tok);
                    else if (rv_strcasecmp(val, "Offset") == 0) out->spinner_offset = next_vec3(&tok);
                    else if (rv_strcasecmp(val, "Axis") == 0) out->spinner_axis = next_vec3(&tok);
                    else if (rv_strcasecmp(val, "AngVel") == 0) out->spinner_ang_vel = next_float(&tok);
                }
            }
        } else if (rv_strcasecmp(key, "AERIAL") == 0) {
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                while (next_token(&tok, val, sizeof(val))) {
                    if (val[0] == '}') break;
                    if (rv_strcasecmp(val, "SecModelNum") == 0) out->aerial_sec_model = next_int(&tok);
                    else if (rv_strcasecmp(val, "TopModelNum") == 0) out->aerial_top_model = next_int(&tok);
                    else if (rv_strcasecmp(val, "Offset") == 0) out->aerial_offset = next_vec3(&tok);
                    else if (rv_strcasecmp(val, "Direction") == 0) out->aerial_dir = next_vec3(&tok);
                    else if (rv_strcasecmp(val, "Length") == 0) out->aerial_length = next_float(&tok);
                    else if (rv_strcasecmp(val, "Stiffness") == 0) out->aerial_stiffness = next_float(&tok);
                    else if (rv_strcasecmp(val, "Damping") == 0) out->aerial_damping = next_float(&tok);
                }
                if (out->aerial_sec_model >= 0 && out->aerial_length > 1.0f) {
                    out->has_aerial = true;
                }
            }
        } else if (rv_strcasecmp(key, "AI") == 0) {
            if (next_token(&tok, val, sizeof(val)) && val[0] == '{') {
                while (next_token(&tok, val, sizeof(val))) {
                    if (val[0] == '}') break;
                    if (rv_strcasecmp(val, "UnderThresh") == 0) out->under_thresh = next_float(&tok);
                    else if (rv_strcasecmp(val, "UnderRange") == 0) out->under_range = next_float(&tok);
                    else if (rv_strcasecmp(val, "UnderFront") == 0) out->under_front = next_float(&tok);
                    else if (rv_strcasecmp(val, "UnderRear") == 0) out->under_rear = next_float(&tok);
                    else if (rv_strcasecmp(val, "UnderMax") == 0) out->under_max = next_float(&tok);
                    else if (rv_strcasecmp(val, "OverMax") == 0) out->over_max = next_float(&tok);
                }
            }
        }
    }

    return true;
}

bool rv_parse_track_inf(const char *text, size_t size, rv_track_inf_t *out) {
    if (!text || !out || size == 0) return false;
    memset(out, 0, sizeof(*out));

    rv_strcopy(out->name, sizeof(out->name), "RE-VOLT TRACK");
    out->far_clip      = 24000.0f;
    out->fog_start     = 20000.0f;
    out->fog_color[0]  = 80;
    out->fog_color[1]  = 144;
    out->fog_color[2]  = 192;
    out->world_rgb_per = 100;
    out->model_rgb_per = 100;

    rv_tok_t tok = { text, text + size };
    char key[96];
    char val[96];

    while (next_token(&tok, key, sizeof(key))) {
        if (rv_strcasecmp(key, "NAME") == 0) {
            if (next_token(&tok, val, sizeof(val))) {
                rv_strcopy(out->name, sizeof(out->name), val);
            }
        } else if (rv_strcasecmp(key, "STARTPOS") == 0) {
            out->start_pos = next_vec3(&tok);
        } else if (rv_strcasecmp(key, "STARTROT") == 0) {
            out->start_rot = next_float(&tok);
        } else if (rv_strcasecmp(key, "FARCLIP") == 0) {
            out->far_clip = next_float(&tok);
        } else if (rv_strcasecmp(key, "FOGSTART") == 0) {
            out->fog_start = next_float(&tok);
        } else if (rv_strcasecmp(key, "FOGCOLOR") == 0) {
            int r = next_int(&tok);
            int g = next_int(&tok);
            int b = next_int(&tok);
            out->fog_color[0] = (uint8_t)RV_CLAMP(r, 0, 255);
            out->fog_color[1] = (uint8_t)RV_CLAMP(g, 0, 255);
            out->fog_color[2] = (uint8_t)RV_CLAMP(b, 0, 255);
        } else if (rv_strcasecmp(key, "WORLDRGBPER") == 0) {
            out->world_rgb_per = next_int(&tok);
        } else if (rv_strcasecmp(key, "MODELRGBPER") == 0) {
            out->model_rgb_per = next_int(&tok);
        }
    }

    return true;
}
