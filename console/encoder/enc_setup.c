#include "enc_setup.h"

#include <math.h>
#include <string.h>

#define NV_NVENC_5_0 1  // El codificador del Tegra X1
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-variable"
#pragma GCC diagnostic ignored "-Wunused-const-variable"
#include "third_party/nvenc_drv.h"
#pragma GCC diagnostic pop
#include "third_party/vic40.h"

#define SLICE_OFFSET 0x200
#define MD_OFFSET    0x280
#define ME_OFFSET    0x300
#define QUANT_OFFSET 0x400
#define WP_OFFSET    0x500
#define NO_REF       (-2)

_Static_assert(sizeof(nvenc_h264_drv_pic_setup_s) == 512, "pic_setup");
_Static_assert(sizeof(nvenc_h264_slice_control_s) == 128, "slice_control");
_Static_assert(sizeof(nvenc_h264_me_control_s) == 192, "me_control");
_Static_assert(sizeof(nvenc_h264_md_control_s) == 128, "md_control");
_Static_assert(sizeof(nvenc_h264_quant_control_s) == 192, "quant_control");
_Static_assert(sizeof(nvenc_pic_stat_s) == 128, "pic_stat");
_Static_assert(sizeof(ConfigStruct) == 1552, "vic");
_Static_assert(sizeof(ConfigStruct) <= VIC_CONFIG_SIZE, "vic");

bool enc_is_setup(uint32_t magic) {
    return magic >> 8 == NV_NVENC_DRV_MAGIC_VALUE >> 8;
}

static void surface(nvenc_h264_surface_cfg_s *s, uint32_t luma_size) {
    s->frame_width_minus1 = ENC_W - 1;
    s->frame_height_minus1 = ENC_H - 1;
    s->sfc_pitch = ENC_W;
    s->sfc_pitch_chroma = ENC_W;
    s->chroma_top_frm_offset = luma_size >> 8;
    s->chroma_bot_offset = luma_size >> 8;
}

void enc_setup(void *out, const EncVariant *variant, const EncFrame *frame) {
    uint8_t *base = out;
    memset(base, 0, ENC_SETUP_SIZE);
    nvenc_h264_drv_pic_setup_s *cfg = out;
    cfg->magic = NV_NVENC_DRV_MAGIC_VALUE;

    surface(&cfg->refpic_cfg, ENC_REF_LUMA);
    cfg->refpic_cfg.tiled_16x16 = 1;
    cfg->outputpic_cfg = cfg->refpic_cfg;
    surface(&cfg->input_cfg, variant->pitch ? ENC_REF_LUMA : ENC_LUMA_SIZE);
    cfg->input_cfg.block_height = variant->block_height;
    cfg->input_cfg.input_bl_mode = variant->bl_mode;

    // Estos valores tienen que coincidir con los de enc_headers().
    cfg->sps_data.profile_idc = 100;
    cfg->sps_data.level_idc = 32;
    cfg->sps_data.chroma_format_idc = 1;
    cfg->sps_data.pic_order_cnt_type = 2;
    cfg->sps_data.log2_max_frame_num_minus4 = 4;
    cfg->sps_data.frame_mbs_only = 1;
    cfg->pps_data.entropy_coding_mode_flag = 1;
    cfg->pps_data.deblocking_filter_control_present_flag = 1;
    cfg->pps_data.transform_8x8_mode_flag = 1;

    nvenc_h264_rc_s *rc = &cfg->rate_control;
    for (int i = 0; i < 3; i++) {
        rc->QP[i] = (uint8_t)frame->qp;
        rc->maxQP[i] = 51;
        rc->rhopbi[i] = 256;
    }
    rc->maxQPD = 6;
    rc->baseQPD = 3;
    rc->framerate = 60;
    rc->gop_length = 0xFFFFFFFF;

    nvenc_h264_pic_control_s *pic = &cfg->pic_control;
    memset(pic->l0, NO_REF, sizeof(pic->l0));
    memset(pic->l1, NO_REF, sizeof(pic->l1));
    if (!frame->idr) {
        pic->l0[0] = 0;
        pic->temp_dist_l0[0] = 2;  // Con este tipo de orden, cada fotograma cuenta dos.
    }
    pic->max_byte_count_before_resid_zero = frame->bitstream_size;
    pic->frame_num = frame->index & 0xFF;
    pic->pic_order_cnt_lsb = (uint16_t)(frame->index * 2);
    pic->idr_pic_id = frame->idr_id & 1;
    pic->slice_control_offset = SLICE_OFFSET;
    pic->me_control_offset = ME_OFFSET;
    pic->md_control_offset = MD_OFFSET;
    pic->q_control_offset = QUANT_OFFSET;
    pic->wp_control_offset = WP_OFFSET;
    pic->hist_buf_size = ((ENC_W + 15) / 16 + 16) * 128;
    pic->bitstream_buf_size = frame->bitstream_size;
    pic->pic_type = frame->idr ? 3 : 0;
    pic->ref_pic_flag = 1;
    pic->slice_mode = 1;
    pic->base_view = 1;
    pic->codec = 3;
    pic->e4byteStartCode = 1;
    pic->slice_stat_offset = 0x80;
    pic->mpec_stat_offset = 0x100;

    nvenc_h264_slice_control_s *slice = (void *)(base + SLICE_OFFSET);
    slice->num_mb = ENC_W / 16 * (ENC_H / 16);
    slice->qp_avr = frame->qp;
    slice->qp_slice_max = 51;

    nvenc_h264_me_control_s *me = (void *)(base + ME_OFFSET);
    me->refinement_mode = 1;
    me->refine_on_search_enable = 1;
    me->mbc_mb_size = variant->mbc_mb_size;
    me->hint_type0 = 0;
    me->hint_type1 = 1;
    me->hint_type2 = 2;
    me->hint_type3 = 3;
    me->hint_type4 = 4;
    nvenc_h264_me_hint_cfg_s *hint = &me->predsrc;
    hint->const_mv_enable = hint->const_mv_search = hint->const_mv_refine = hint->const_mv_explicit = 1;
    hint->self_spatial_enable = hint->self_spatial_search = 1;
    hint->self_spatial_refine = hint->self_spatial_explicit = 1;
    hint->self_spatial_stamp_l0 = 1;
    if (variant->temporal) {
        hint->self_temporal_enable = hint->self_temporal_search = 1;
        hint->self_temporal_refine = hint->self_temporal_explicit = 1;
        hint->self_temporal_stamp_l0 = 1;
    }
    // Dos formas de buscar alrededor de cada pista: todo el cuadro de 8x8, y uno de cada dos puntos.
    nvenc_h264_me_stamp_s *shapes[8] = { &me->shape0, &me->shape1, &me->shape2, &me->shape3,
                                         &me->shape4, &me->shape5, &me->shape6, &me->shape7 };
    for (int i = 0; i < 8; i++) {
        shapes[i]->bitmask[0] = i ? 0x55AA55AA : 0xFFFFFFFF;
        shapes[i]->bitmask[1] = i ? 0x55AA55AA : 0xFFFFFFFF;
    }

    nvenc_h264_md_control_s *md = (void *)(base + MD_OFFSET);
    md->intra_luma4x4_mode_enable = 0x1FF;
    md->intra_luma8x8_mode_enable = 0x1FF;
    md->intra_luma16x16_mode_enable = 0xF;
    md->intra_chroma_mode_enable = 0xF;
    md->l0_part_16x16_enable = md->l0_part_16x8_enable = 1;
    md->l0_part_8x16_enable = md->l0_part_8x8_enable = 1;
    md->pskip_enable = 1;
    md->intra_nxn_bias_multiplier = 24;
    md->intra_most_prob_bias_multiplier = 4;
    md->mv_cost_enable = 1;
    md->mv_cost_predictor_control = 1;
    md->ip_search_mode = 7;

    // Redondeo habitual de H.264: un tercio en fotogramas completos y un sexto en el resto.
    nvenc_h264_quant_control_s *quant = (void *)(base + QUANT_OFFSET);
    for (int i = 0; i < 16; i++) {
        quant->dz_4x4_YI[i] = quant->dz_8x8_YI[i] = 682;
        quant->dz_4x4_YP[i] = quant->dz_8x8_YP[i] = 341;
    }
    quant->dz_4x4_CI = 682;
    quant->dz_4x4_CP = 341;
}

EncStatus enc_status(const void *status) {
    nvenc_pic_stat_s s;
    memcpy(&s, status, sizeof(s));
    return (EncStatus){ s.error_status, s.ucode_error_status, s.total_bit_count, s.cycle_count,
                        s.intra_mb_count, s.inter_mb_count, s.avgQP };
}

typedef struct {
    uint8_t *data;
    size_t max, bytes;
    uint32_t current;
    int bits, zeros;
} Writer;

static void put_byte(Writer *w, uint8_t value, bool escape) {
    if (escape && w->zeros >= 2 && value <= 3) {
        if (w->bytes < w->max)
            w->data[w->bytes] = 3;
        w->bytes++;
        w->zeros = 0;
    }
    if (w->bytes < w->max)
        w->data[w->bytes] = value;
    w->bytes++;
    w->zeros = value ? 0 : w->zeros + 1;
}

static void put(Writer *w, uint32_t value, int count) {
    while (count--) {
        w->current = w->current << 1 | (value >> count & 1);
        if (++w->bits == 8) {
            put_byte(w, (uint8_t)w->current, true);
            w->current = 0;
            w->bits = 0;
        }
    }
}

static void put_ue(Writer *w, uint32_t value) {
    int bits = 0;
    while ((value + 1) >> (bits + 1))
        bits++;
    put(w, 0, bits);
    put(w, value + 1, bits + 1);
}

static void begin_nal(Writer *w, uint8_t type) {
    const uint8_t start[] = { 0, 0, 0, 1, type };
    for (size_t i = 0; i < sizeof(start); i++)
        put_byte(w, start[i], false);
    w->zeros = 0;
}

static void end_nal(Writer *w) {
    put(w, 1, 1);
    while (w->bits)
        put(w, 0, 1);
}

size_t enc_headers(uint8_t *out, size_t max) {
    Writer w = { .data = out, .max = max };
    begin_nal(&w, 0x67);
    put(&w, 100, 8);   // Perfil High
    put(&w, 0, 8);
    put(&w, 32, 8);    // Nivel 3.2: 720p a 60
    put_ue(&w, 0);
    put_ue(&w, 1);     // 4:2:0
    put_ue(&w, 0);
    put_ue(&w, 0);
    put(&w, 0, 2);
    put_ue(&w, 4);     // log2_max_frame_num_minus4
    put_ue(&w, 2);     // Los fotogramas se muestran en el orden en que llegan
    put_ue(&w, 1);     // Una referencia
    put(&w, 0, 1);
    put_ue(&w, ENC_W / 16 - 1);
    put_ue(&w, ENC_H / 16 - 1);
    put(&w, 1, 1);     // Sin entrelazar
    put(&w, 1, 1);
    put(&w, 0, 1);     // 1280x720 exactos: sin recorte
    put(&w, 1, 1);     // VUI
    put(&w, 0, 2);
    put(&w, 1, 1);     // Color BT.709, rango limitado
    put(&w, 5, 3);
    put(&w, 0, 1);
    put(&w, 1, 1);
    put(&w, 1, 8);
    put(&w, 1, 8);
    put(&w, 1, 8);
    put(&w, 0, 5);     // Sin posición de croma, tiempos ni HRD, ni pic_struct
    put(&w, 1, 1);     // Límites: ningún fotograma se retiene
    put(&w, 1, 1);
    put_ue(&w, 0);
    put_ue(&w, 0);
    put_ue(&w, 13);    // Movimiento de hasta 2048 píxeles a lo ancho y 512 a lo alto
    put_ue(&w, 11);
    put_ue(&w, 0);
    put_ue(&w, 1);
    end_nal(&w);

    begin_nal(&w, 0x68);
    put_ue(&w, 0);
    put_ue(&w, 0);
    put(&w, 1, 1);     // CABAC
    put(&w, 0, 1);
    put_ue(&w, 0);
    put_ue(&w, 0);
    put_ue(&w, 0);
    put(&w, 0, 3);
    put_ue(&w, 0);     // QP inicial 26
    put_ue(&w, 0);
    put_ue(&w, 0);
    put(&w, 1, 1);
    put(&w, 0, 2);
    put(&w, 1, 1);     // Transformada de 8x8
    put(&w, 0, 1);
    put_ue(&w, 0);
    end_nal(&w);
    return w.bytes <= max ? w.bytes : 0;
}

size_t bl_offset(uint32_t x, uint32_t y, uint32_t pitch, uint32_t block_gobs) {
    size_t block = (size_t)block_gobs * 512;
    size_t row = y / (8 * block_gobs) * (pitch / 64) * block;
    size_t gob = (y / 8 % block_gobs) * 512;
    return row + x / 64 * block + gob + x % 64 / 32 * 256 + y % 8 / 2 * 64 + x % 32 / 16 * 32 + y % 2 * 16 + x % 16;
}

void test_rgba(uint32_t x, uint32_t y, uint32_t t, uint8_t rgba[4]) {
    static const uint8_t bars[8][3] = { { 255, 255, 255 }, { 255, 255, 0 }, { 0, 255, 255 }, { 0, 255, 0 },
                                        { 255, 0, 255 }, { 255, 0, 0 }, { 0, 0, 255 }, { 0, 0, 0 } };
    rgba[3] = 255;
    if (y < ENC_H / 4) {  // Barras fijas: dicen si los colores salen bien
        memcpy(rgba, bars[x / (ENC_W / 8) % 8], 3);
        return;
    }
    uint32_t u = x + t * 6, v = y + t * 2;
    bool square = u / 48 % 2 == v / 48 % 2;
    rgba[0] = square ? (uint8_t)(u / 6) : 40;
    rgba[1] = square ? 60 : (uint8_t)(v / 3);
    rgba[2] = (uint8_t)(128 + (int)(u % 97) - 48);
}

void test_yuv(uint32_t x, uint32_t y, uint32_t t, uint8_t yuv[3]) {
    uint8_t c[4];
    test_rgba(x, y, t, c);
    yuv[0] = (uint8_t)(16 + (47 * c[0] + 157 * c[1] + 16 * c[2] + 128) / 256);
    yuv[1] = (uint8_t)(128 + (-26 * c[0] - 87 * c[1] + 112 * c[2] + 128) / 256);
    yuv[2] = (uint8_t)(128 + (112 * c[0] - 102 * c[1] - 10 * c[2] + 128) / 256);
}

void test_nv12(uint8_t *out, uint32_t t, bool pitch) {
    uint8_t yuv[3];
    uint8_t *chroma = out + (pitch ? ENC_REF_LUMA : ENC_LUMA_SIZE);
    for (uint32_t y = 0; y < ENC_H; y++)
        for (uint32_t x = 0; x < ENC_W; x++) {
            test_yuv(x, y, t, yuv);
            out[pitch ? y * ENC_W + x : bl_offset(x, y, ENC_W, ENC_BLOCK_GOBS)] = yuv[0];
            if (x % 2 || y % 2)
                continue;
            size_t at = pitch ? y / 2 * ENC_W + x : bl_offset(x, y / 2, ENC_W, ENC_BLOCK_GOBS);
            chroma[at] = yuv[1];
            chroma[at + 1] = yuv[2];
        }
}

int enc_match(const uint8_t *reference, uint32_t t) {
    uint64_t error = 0;
    uint8_t yuv[3];
    for (uint32_t y = 0; y < ENC_H; y++)
        for (uint32_t x = 0; x < ENC_W; x++) {
            test_yuv(x, y, t, yuv);
            // La referencia va en cuadros de 16x16, uno detrás de otro.
            int d = reference[(y / 16 * (ENC_W / 16) + x / 16) * 256 + y % 16 * 16 + x % 16] - yuv[0];
            error += (uint64_t)(d * d);
        }
    if (!error)
        return 9999;
    return (int)(1000 * log10(255.0 * 255.0 * ENC_W * ENC_H / (double)error));
}

// Coeficientes con signo de 20 bits, de color RGB completo a BT.709 limitado.
static uint64_t coeff(int value) {
    return (uint64_t)(uint32_t)value & 0xFFFFF;
}

size_t vic_setup(void *out, const VicSource *source) {
    ConfigStruct *c = out;
    memset(out, 0, VIC_CONFIG_SIZE);
    c->outputConfig.TargetRectRight = ENC_W - 1;
    c->outputConfig.TargetRectBottom = ENC_H - 1;
    c->outputConfig.BackgroundAlpha = 1023;

    OutputSurfaceConfig *o = &c->outputSurfaceConfig;
    o->OutPixelFormat = 67;  // NV12
    o->OutBlkKind = 1;
    o->OutBlkHeight = 2;     // log2 de ENC_BLOCK_GOBS
    o->OutSurfaceWidth = ENC_W - 1;
    o->OutSurfaceHeight = ENC_H - 1;
    o->OutLumaWidth = ENC_W - 1;
    o->OutLumaHeight = ENC_LUMA_ROWS - 1;
    o->OutChromaWidth = ENC_W / 2 - 1;
    o->OutChromaHeight = ENC_CHROMA_ROWS - 1;

    SlotConfig *slot = &c->slotStruct[0].slotConfig;
    slot->SlotEnable = 1;
    slot->CurrentFieldEnable = 1;
    slot->PlanarAlpha = 1023;
    slot->ConstantAlpha = 1;
    slot->SoftClampHigh = 1023;
    slot->SourceRectRight = (uint64_t)(source->width - 1) << 16;
    slot->SourceRectBottom = (uint64_t)(source->height - 1) << 16;
    slot->DestRectRight = ENC_W - 1;
    slot->DestRectBottom = ENC_H - 1;

    SlotSurfaceConfig *s = &c->slotStruct[0].slotSurfaceConfig;
    s->SlotPixelFormat = source->format;
    s->SlotBlkKind = 1;
    s->SlotBlkHeight = source->block_gobs_log2;
    s->SlotCacheWidth = 2;
    s->SlotSurfaceWidth = source->width - 1;
    s->SlotSurfaceHeight = source->height - 1;
    s->SlotLumaWidth = source->pitch / 4 - 1;
    s->SlotLumaHeight = source->rows - 1;
    s->SlotChromaWidth = 16383;
    s->SlotChromaHeight = 16383;

    if (source->matrix) {
        // Filas: Y, U, V. Columnas: R, G, B y el desplazamiento.
        static const int yuv[3][4] = { { 47, 157, 16, 64 }, { -26, -87, 112, 512 }, { 112, -102, -10, 512 } };
        static const int order[2][3] = { { 0, 1, 2 }, { 1, 0, 2 } };  // Qué fila va a cada salida: Y U V, o U Y V
        const int *row = order[source->matrix - 1];
        MatrixStruct *m = &c->slotStruct[0].colorMatrixStruct;
        m->matrix_enable = 1;
        m->matrix_r_shift = 8;
        m->matrix_coeff00 = coeff(yuv[row[0]][0]);
        m->matrix_coeff01 = coeff(yuv[row[0]][1]);
        m->matrix_coeff02 = coeff(yuv[row[0]][2]);
        m->matrix_coeff03 = coeff(yuv[row[0]][3] << 8);
        m->matrix_coeff10 = coeff(yuv[row[1]][0]);
        m->matrix_coeff11 = coeff(yuv[row[1]][1]);
        m->matrix_coeff12 = coeff(yuv[row[1]][2]);
        m->matrix_coeff13 = coeff(yuv[row[1]][3] << 8);
        m->matrix_coeff20 = coeff(yuv[row[2]][0]);
        m->matrix_coeff21 = coeff(yuv[row[2]][1]);
        m->matrix_coeff22 = coeff(yuv[row[2]][2]);
        m->matrix_coeff23 = coeff(yuv[row[2]][3] << 8);
    }
    return sizeof(ConfigStruct);
}
