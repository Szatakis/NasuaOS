// Intel High Definition Audio (HDA) controller driver.
//
// Brings up the PCI HDA function, speaks verbs to the codec over the
// immediate-command registers (with CORB/RIRB DMA rings as fallback),
// routes PCM playback through a stream descriptor with a per-page BDL.
// Playback is polled (SD_LPIB wrap detection); no IRQ routing required.

#include "../driver.hpp"

#include <string.h>

#include "drivers/pci/driver.hpp"
#include "drivers/memory/driver.hpp"
#include "drivers/uart/driver.hpp"
#include "drivers/timer/driver.hpp"
#include "system/sysfunc/logger/logger.hpp"
#include "libs/asm/asm.hpp"

namespace AudioHda
{
    // Global registers (byte offsets from MMIO base)
    #define HDA_GCAP       0x00
    #define HDA_GCTL       0x08
    #define HDA_STATESTS   0x0e
    #define HDA_INTCTL     0x20
    #define HDA_CORBLBASE  0x40
    #define HDA_CORBUBASE  0x44
    #define HDA_CORBWP     0x48
    #define HDA_CORBRP     0x4a
    #define HDA_CORBCTL    0x4c
    #define HDA_CORBSIZE   0x4e
    #define HDA_RIRBLBASE  0x50
    #define HDA_RIRBUBASE  0x54
    #define HDA_RIRBWP     0x58
    #define HDA_RINTCNT    0x5a
    #define HDA_RIRBCTL    0x5c
    #define HDA_RIRBSIZE   0x5e
    #define HDA_ICOI       0x60
    #define HDA_ICII       0x64
    #define HDA_ICIS       0x68

    #define HDA_SD_BASE    0x80
    #define HDA_SD_STRIDE  0x20

    // Stream descriptor offsets (within one 0x20-byte SD block)
    #define SD_CTL        0x00
    #define SD_STS        0x03
    #define SD_LPIB       0x04
    #define SD_CBL        0x08
    #define SD_LVI        0x0c
    #define SD_FORMAT     0x12
    #define SD_BDLPL      0x18
    #define SD_BDPU       0x1c

    #define GCTL_RESET    (1u << 0)
    #define GCTL_UNSOL    (1u << 8)

    #define CORBRP_RST    (1u << 15)
    #define CORBCTL_RUN   (1u << 1)
    #define RIRBWP_RST    (1u << 15)
    #define RIRBCTL_DMA   (1u << 0)
    #define RIRBCTL_IRQ   (1u << 1)

    #define IRS_BUSY      (1u << 0)
    #define IRS_VALID     (1u << 1)

    #define SD_CTL_SRST   (1u << 0)
    #define SD_CTL_RUN    (1u << 1)
    #define SD_CTL_IOCE   (1u << 2)
    #define SD_STS_BCIS   0x04

    // Codec verbs
    #define V_GET_PARAM          0xf00
    #define V_GET_CONFIG_DEFAULT 0xf1c
    #define V_GET_CONNECT_LIST   0xf02
    #define V_SET_STREAM_FORMAT  0x200   // 4-bit verb, 16-bit payload
    #define V_SET_AMP_GAIN_MUTE  0x300   // 4-bit verb, 16-bit payload
    #define V_SET_CONNECT_SEL    0x701
    #define V_SET_POWER_STATE    0x705
    #define V_SET_STREAM_ID      0x706
    #define V_SET_PIN_CTL        0x707
    #define V_SET_EAPD           0x70c

    #define PAR_VENDOR_ID     0x00
    #define PAR_NODE_COUNT    0x04
    #define PAR_FUNCTION_TYPE 0x05
    #define PAR_WIDGET_CAP    0x09
    #define PAR_PIN_CAP       0x0c
    #define PAR_CONN_LIST_LEN 0x0e
    #define PAR_AMP_OUT_CAP   0x12

    #define WIDGET_AUDIO_OUT 0x0
    #define WIDGET_MIXER     0x2
    #define WIDGET_SELECTOR  0x3
    #define WIDGET_PIN       0x4

    #define WCAP_TYPE_SHIFT 20
    #define WCAP_TYPE_MASK  0xf
    #define WCAP_CONN_LIST  (1u << 8)

    #define GRP_AUDIO_FUNCTION 0x01

    #define PINCAP_OUT  (1u << 4)
    #define PINCAP_EAPD (1u << 16)

    #define PINCTL_OUT_EN (1u << 5)
    #define PINCTL_HP_EN  (1u << 6)

    // SET_AMP_GAIN_MUTE (0x300) payload layout:
    //   bit 15 SetOutput, bit 14 SetInput, bit 13 SetLeft, bit 12 SetRight,
    //   bits 11:8 Index, bit 7 Mute, bits 6:0 Gain.
    #define AMP_SET_OUTPUT (1u << 15)
    #define AMP_SET_LEFT   (1u << 13)
    #define AMP_SET_RIGHT  (1u << 12)
    #define AMP_GAIN(g)    ((g) & 0x7f)

    #define PWRST_D0 0x00

    #define MAX_WIDGETS   64
    #define MAX_CODECS    4
    #define MAX_PATH      8
    #define PLAY_STREAM_TAG 1

    // Playback chunk: 64 pages of 4 KiB = 256 KiB stereo 48 kHz 16-bit
    // (~1.37 s). Larger chunks mean fewer stream restarts, which keeps
    // emulated controllers (e.g. VirtualBox) from starving between buffers.
    constexpr uint32_t PLAY_PAGES = 64;
    constexpr uint32_t PLAY_CHUNK_BYTES = PLAY_PAGES * 4096;

    struct Widget
    {
        uint16_t nid;
        uint8_t type;
        uint32_t wcap;
        uint32_t pincap;
        uint32_t defconf;
        uint8_t conns[16];
        uint8_t num_conns;
    };

    struct Codec
    {
        uint8_t addr;
        int afg_nid;
        int dac_nid;
        int pin_nid;
        uint32_t pin_pincap;
        uint8_t path_nids[MAX_WIDGETS];
        uint8_t path_len;
        uint8_t num_widgets;
        Widget widgets[MAX_WIDGETS];
    };

    static volatile uint8_t* mmio = nullptr;
    static Codec codecs[MAX_CODECS];
    static int codec_count = 0;
    static int dac_codec = -1;
    static uint16_t dac_nid = 0;
    static uint16_t stream_tag = PLAY_STREAM_TAG;
    static uint32_t out_stream = 0;      // stream descriptor index
    static uint16_t stream_format = 0;   // 16-bit stereo 48 kHz
    static bool use_imm = false;

    // CORB/RIRB state
    static volatile uint32_t* corb_buf = nullptr;
    static volatile uint32_t* rirb_buf = nullptr;
    static uint64_t corb_wp = 0;

    static inline uint32_t rd8(uint16_t off)  { return *reinterpret_cast<volatile uint8_t*>(mmio + off); }
    static inline uint32_t rd16(uint16_t off) { return *reinterpret_cast<volatile uint16_t*>(mmio + off); }
    static inline uint32_t rd32(uint16_t off) { return *reinterpret_cast<volatile uint32_t*>(mmio + off); }
    static inline void wr8(uint16_t off, uint32_t v)  { *reinterpret_cast<volatile uint8_t*>(mmio + off) = static_cast<uint8_t>(v); }
    static inline void wr16(uint16_t off, uint32_t v) { *reinterpret_cast<volatile uint16_t*>(mmio + off) = static_cast<uint16_t>(v); }
    static inline void wr32(uint16_t off, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(mmio + off) = v; }

    static inline uint32_t sd_base(uint32_t stream)
    {
        return HDA_SD_BASE + stream * HDA_SD_STRIDE;
    }
    static inline uint32_t sd_rd32(uint32_t stream, uint16_t off) { return rd32(sd_base(stream) + off); }
    static inline void sd_wr32(uint32_t stream, uint16_t off, uint32_t v) { wr32(sd_base(stream) + off, v); }
    static inline uint16_t sd_rd16(uint32_t stream, uint16_t off) { return static_cast<uint16_t>(rd16(sd_base(stream) + off)); }
    static inline void sd_wr16(uint32_t stream, uint16_t off, uint32_t v) { wr16(sd_base(stream) + off, v); }
    static inline void sd_wr8(uint32_t stream, uint16_t off, uint32_t v) { wr8(sd_base(stream) + off, v); }

    static inline uint64_t phys_to_virt(uint64_t phys)
    {
        return phys + Memory::paging::get_hhdm_offset();
    }

    // ------------------------------------------------------------------
    // Verb transport
    // ------------------------------------------------------------------

    static uint32_t make_verb12(uint8_t codec, uint16_t nid, uint32_t verb, uint32_t payload8)
    {
        return (static_cast<uint32_t>(codec & 0xf) << 28) |
               (static_cast<uint32_t>(nid & 0xff) << 20) |
               ((verb & 0xfff) << 8) |
               (payload8 & 0xff);
    }

    static uint32_t make_verb4(uint8_t codec, uint16_t nid, uint32_t verb4, uint32_t payload16)
    {
        // 4-bit verb ids are given in the 0x?00 form (0x200, 0x300); the wire
        // format keeps only the high nibble in bits 19:16.
        return (static_cast<uint32_t>(codec & 0xf) << 28) |
               (static_cast<uint32_t>(nid & 0xff) << 20) |
               ((verb4 >> 8) << 16) |
               (payload16 & 0xffff);
    }

    // Immediate command interface (ICOI/ICII/ICIS).
    // ICIS: bit0 = ICB (busy), bit1 = IRV (response valid).
    static uint32_t verb_imm(uint32_t cmd)
    {
        // Absent codec addresses can leave the interface busy; bound every
        // wait so probing all 16 addresses stays fast.
        const uint64_t busy_deadline = Timer::pit_get_ticks() + 1;
        for (uint32_t i = 0; i < 500000 && Timer::pit_get_ticks() < busy_deadline; ++i)
        {
            if ((rd16(HDA_ICIS) & 0x1) == 0)
            {
                break;
            }
        }
        wr32(HDA_ICOI, cmd);
        wr16(HDA_ICIS, 0x3);
        // Codec verbs answer in microseconds; cap the wait at ~10 ms so
        // probing absent codec addresses does not stall the boot for seconds.
        const uint64_t deadline = Timer::pit_get_ticks() + 1;
        bool ready = false;
        for (uint32_t i = 0; i < 500000 && Timer::pit_get_ticks() < deadline; ++i)
        {
            if (rd16(HDA_ICIS) & 0x2)
            {
                ready = true;
                break;
            }
        }
        if (!ready)
        {
            return 0;
        }
        const uint32_t resp = rd32(HDA_ICII);
        wr16(HDA_ICIS, 0x2);
        return resp;
    }

    // CORB/RIRB DMA ring path. Commands and responses stay in lockstep:
    // the response to the command written at index i lands at RIRB[i].
    static uint32_t verb_corb(uint32_t cmd)
    {
        corb_wp = (corb_wp >= 255) ? 1 : corb_wp + 1;
        corb_buf[corb_wp] = cmd;
        wr16(HDA_CORBWP, static_cast<uint16_t>(corb_wp));

        const uint64_t deadline = Timer::pit_get_ticks() + 1;
        for (uint32_t i = 0; i < 500000 && Timer::pit_get_ticks() < deadline; ++i)
        {
            if ((rd16(HDA_RIRBWP) & 0xff) == corb_wp)
            {
                break;
            }
        }
        return rirb_buf[corb_wp * 2];
    }

    static uint32_t verb(uint8_t codec, uint16_t nid, uint32_t verb_id,
                         uint32_t payload, bool is4bit)
    {
        const uint32_t cmd = is4bit
            ? make_verb4(codec, nid, verb_id, payload)
            : make_verb12(codec, nid, verb_id, payload);
        return use_imm ? verb_imm(cmd) : verb_corb(cmd);
    }

    static uint32_t get_param(uint8_t codec, uint16_t nid, uint32_t param)
    {
        return verb(codec, nid, V_GET_PARAM, param, false);
    }

    static uint32_t get_verb(uint8_t codec, uint16_t nid, uint32_t verb_id, uint32_t payload, bool is4bit)
    {
        return verb(codec, nid, verb_id, payload, is4bit);
    }

    static void set_verb(uint8_t codec, uint16_t nid, uint32_t verb_id, uint32_t payload, bool is4bit)
    {
        (void)verb(codec, nid, verb_id, payload, is4bit);
    }

    // ------------------------------------------------------------------
    // Codec graph
    // ------------------------------------------------------------------

    static Widget* find_widget(Codec& codec, uint16_t nid)
    {
        for (uint8_t i = 0; i < codec.num_widgets; ++i)
        {
            if (codec.widgets[i].nid == nid)
            {
                return &codec.widgets[i];
            }
        }
        return nullptr;
    }

    // Depth-first search from a pin complex back to an audio-output (DAC)
    // widget through mixers and selectors.
    static bool find_output_path(Codec& codec, uint16_t nid, uint16_t* path,
                                 uint8_t depth, uint8_t* path_len)
    {
        if (depth >= MAX_PATH || *path_len >= MAX_WIDGETS)
        {
            return false;
        }
        for (uint8_t i = 0; i < *path_len; ++i)
        {
            if (path[i] == nid)
            {
                return false;
            }
        }
        path[(*path_len)++] = nid;

        const uint32_t wcap = get_param(codec.addr, nid, PAR_WIDGET_CAP);
        const uint8_t type = static_cast<uint8_t>((wcap >> WCAP_TYPE_SHIFT) & WCAP_TYPE_MASK);
        if (type == WIDGET_AUDIO_OUT)
        {
            return true;
        }
        if (type != WIDGET_PIN && type != WIDGET_MIXER && type != WIDGET_SELECTOR)
        {
            --(*path_len);
            return false;
        }

        Widget* w = find_widget(codec, nid);
        const uint8_t conns = w != nullptr ? w->num_conns : 0;
        for (uint8_t i = 0; i < conns; ++i)
        {
            const uint16_t conn = w->conns[i];
            if (conn == 0)
            {
                continue;
            }
            if (find_output_path(codec, conn, path, depth + 1, path_len))
            {
                return true;
            }
        }

        --(*path_len);
        return false;
    }

    static void select_connection(uint8_t codec, Widget& widget, uint16_t target)
    {
        for (uint8_t i = 0; i < widget.num_conns; ++i)
        {
            if (widget.conns[i] == target)
            {
                set_verb(codec, widget.nid, V_SET_CONNECT_SEL, i, false);
                return;
            }
        }
    }

    static uint8_t volume_gain = 0x60; // ~75 %

    static void unmute_widget(uint8_t codec, uint16_t nid)
    {
        // PAR_AMP_OUT_CAP: bits 13:8 = number of gain steps, bit 14 = mute.
        const uint32_t cap = get_param(codec, nid, PAR_AMP_OUT_CAP);
        uint32_t max_gain = (cap >> 8) & 0x3f;
        if (max_gain != 0)
        {
            --max_gain; // steps count includes step 0
        }
        else
        {
            max_gain = 0x50; // conservative fallback
        }
        uint32_t gain = volume_gain < max_gain ? volume_gain : max_gain;
        const uint32_t payload = AMP_SET_OUTPUT | AMP_SET_LEFT | AMP_SET_RIGHT |
                                 AMP_GAIN(gain); // mute bit 0 = unmuted
        set_verb(codec, nid, V_SET_AMP_GAIN_MUTE, payload, true);
    }

    static void parse_codec(Codec& codec)
    {
        codec.afg_nid = -1;
        codec.dac_nid = -1;
        codec.pin_nid = -1;
        codec.pin_pincap = 0;
        codec.num_widgets = 0;

        // GET_PARAMETER Node Count (0x04): bits 23:16 = start NID,
        // bits 15:8 = reserved, bits 7:0 = number of nodes in the subtree.
        const uint32_t root_sub = get_param(codec.addr, 0, PAR_NODE_COUNT);
        const uint16_t fg_start = static_cast<uint16_t>((root_sub >> 16) & 0xff);
        const uint16_t fg_count = static_cast<uint16_t>(root_sub & 0xff);
        for (uint16_t fg = fg_start; fg < fg_start + fg_count; ++fg)
        {
            if ((get_param(codec.addr, fg, PAR_FUNCTION_TYPE) & 0xff) == GRP_AUDIO_FUNCTION)
            {
                codec.afg_nid = fg;
                break;
            }
        }
        if (codec.afg_nid < 0)
        {
            return;
        }

        const uint32_t sub = get_param(codec.addr, static_cast<uint16_t>(codec.afg_nid), PAR_NODE_COUNT);
        const uint16_t start = static_cast<uint16_t>((sub >> 16) & 0xff);
        const uint16_t count = static_cast<uint16_t>(sub & 0xff);
        if (count > MAX_WIDGETS)
        {
            return;
        }
        codec.num_widgets = static_cast<uint8_t>(count);

        for (uint16_t i = 0; i < count; ++i)
        {
            Widget& w = codec.widgets[i];
            w.nid = static_cast<uint16_t>(start + i);
            w.wcap = get_param(codec.addr, w.nid, PAR_WIDGET_CAP);
            w.type = static_cast<uint8_t>((w.wcap >> WCAP_TYPE_SHIFT) & WCAP_TYPE_MASK);
            w.pincap = 0;
            w.defconf = 0;
            w.num_conns = 0;

            if ((w.wcap & WCAP_CONN_LIST) != 0)
            {
                const uint32_t cl = get_param(codec.addr, w.nid, PAR_CONN_LIST_LEN);
                uint8_t n = static_cast<uint8_t>(cl & 0x7f);
                if (n > 16)
                {
                    n = 16;
                }
                for (uint8_t j = 0; j < n; j += 4)
                {
                    const uint32_t resp = get_verb(codec.addr, w.nid, V_GET_CONNECT_LIST, j & ~3u, false);
                    const uint8_t remain = static_cast<uint8_t>(n - j);
                    const uint8_t take = remain < 4 ? remain : 4;
                    for (uint8_t k = 0; k < take; ++k)
                    {
                        w.conns[w.num_conns++] = static_cast<uint8_t>((resp >> (8 * k)) & 0xff);
                    }
                }
            }

            if (w.type == WIDGET_PIN)
            {
                w.pincap = get_param(codec.addr, w.nid, PAR_PIN_CAP);
                w.defconf = get_verb(codec.addr, w.nid, V_GET_CONFIG_DEFAULT, 0, false);
            }
        }
    }

    static uint8_t pin_rank(const Widget& w)
    {
        // CONFIG_DEFAULT device type: bits 29:24 (6 bits), connectivity
        // bits 31:30, location bits 23:20.
        const uint32_t device = (w.defconf >> 24) & 0x3f;
        const uint32_t conn = (w.defconf >> 30) & 0x3;
        if (conn == 1)
        {
            return 0xff; // no physical connection
        }
        switch (device)
        {
            case 0x1: return 0; // speaker / internal
            case 0x2: return 1; // headphone
            case 0x0: return 2; // line out
            default:  return 3;
        }
    }

    static bool setup_codec(Codec& codec)
    {
        if (codec.afg_nid < 0)
        {
            return false;
        }

        set_verb(codec.addr, static_cast<uint16_t>(codec.afg_nid), V_SET_POWER_STATE, PWRST_D0, false);

        // Locate DAC and best output pin.
        int dac = -1;
        int best_pin = -1;
        uint8_t best_rank = 0xff;
        for (uint8_t i = 0; i < codec.num_widgets; ++i)
        {
            Widget& w = codec.widgets[i];
            if (w.type == WIDGET_AUDIO_OUT && dac < 0)
            {
                dac = w.nid;
            }
            if (w.type == WIDGET_PIN && (w.pincap & PINCAP_OUT) != 0)
            {
                const uint8_t rank = pin_rank(w);
                if (rank < best_rank)
                {
                    best_rank = rank;
                    best_pin = w.nid;
                }
            }
        }
        if (dac < 0 || best_pin < 0 || best_rank == 0xff)
        {
            return false;
        }
        codec.dac_nid = static_cast<int16_t>(dac);
        codec.pin_nid = static_cast<int16_t>(best_pin);

        // Walk pin -> ... -> DAC and wire every hop.
        uint16_t path[MAX_WIDGETS];
        uint8_t path_len = 0;
        if (!find_output_path(codec, static_cast<uint16_t>(best_pin), path,
                              0, &path_len) || path_len < 2)
        {
            return false;
        }

        codec.path_len = path_len;
        for (uint8_t i = 0; i < path_len; ++i)
        {
            codec.path_nids[i] = static_cast<uint8_t>(path[i]);
            set_verb(codec.addr, path[i], V_SET_POWER_STATE, PWRST_D0, false);
            unmute_widget(codec.addr, path[i]);
        }
        for (uint8_t i = 0; i + 1 < path_len; ++i)
        {
            Widget* w = find_widget(codec, path[i]);
            if (w != nullptr)
            {
                select_connection(codec.addr, *w, path[i + 1]);
            }
        }

        Widget* pin = find_widget(codec, static_cast<uint16_t>(best_pin));
        const uint32_t pin_ctl = PINCTL_OUT_EN | PINCTL_HP_EN;
        set_verb(codec.addr, static_cast<uint16_t>(best_pin), V_SET_PIN_CTL, pin_ctl, false);
        if (pin != nullptr && (pin->pincap & PINCAP_EAPD) != 0)
        {
            set_verb(codec.addr, static_cast<uint16_t>(best_pin), V_SET_EAPD, 0x02, false);
        }

        return true;
    }

    // ------------------------------------------------------------------
    // Controller bring-up
    // ------------------------------------------------------------------

    // BAR registers are reached through the higher-half direct map; the
    // HHDM covers the PCI MMIO address range.
    static bool map_mmio(uint64_t phys)
    {
        mmio = reinterpret_cast<volatile uint8_t*>(phys_to_virt(phys));
        return true;
    }

    static void reset_controller()
    {
        wr32(HDA_INTCTL, 0);
        wr16(HDA_STATESTS, 0x7fff);

        // CRST is cleared by the controller once the reset completes.
        wr32(HDA_GCTL, rd32(HDA_GCTL) | GCTL_RESET);
        for (uint32_t i = 0; i < 400 && (rd32(HDA_GCTL) & GCTL_RESET); ++i)
        {
            Timer::sleep(1);
        }
        Timer::sleep(2);
    }

    static bool alloc_corb_rirb()
    {
        // CORB: 256 entries * 4 B = 1 KiB. RIRB: 256 entries * 8 B = 2 KiB.
        const uint64_t corb_phys = Memory::pmm::alloc_page();
        const uint64_t rirb_phys = Memory::pmm::alloc_page();
        if (corb_phys == 0 || rirb_phys == 0)
        {
            if (corb_phys) Memory::pmm::free_page(corb_phys);
            if (rirb_phys) Memory::pmm::free_page(rirb_phys);
            return false;
        }

        corb_buf = reinterpret_cast<volatile uint32_t*>(phys_to_virt(corb_phys));
        rirb_buf = reinterpret_cast<volatile uint32_t*>(phys_to_virt(rirb_phys));
        Memory::memset(const_cast<uint32_t*>(corb_buf), 0, 1024);
        Memory::memset(const_cast<uint32_t*>(rirb_buf), 0, 2048);

        // Stop engines while programming.
        wr8(HDA_CORBCTL, 0);
        wr8(HDA_RIRBCTL, 0);

        wr32(HDA_CORBLBASE, static_cast<uint32_t>(corb_phys));
        wr32(HDA_CORBUBASE, static_cast<uint32_t>(corb_phys >> 32));
        wr8(HDA_CORBSIZE, 0x02); // 256 entries
        wr16(HDA_CORBRP, CORBRP_RST);
        for (uint32_t i = 0; i < 100 && (rd16(HDA_CORBRP) & CORBRP_RST); ++i) { Timer::sleep(1); }
        wr16(HDA_CORBRP, 0);
        wr16(HDA_CORBWP, 0);
        corb_wp = 0;

        wr32(HDA_RIRBLBASE, static_cast<uint32_t>(rirb_phys));
        wr32(HDA_RIRBUBASE, static_cast<uint32_t>(rirb_phys >> 32));
        wr8(HDA_RIRBSIZE, 0x02);
        wr16(HDA_RIRBWP, RIRBWP_RST);
        wr16(HDA_RINTCNT, 1);

        wr8(HDA_CORBCTL, CORBCTL_RUN);
        wr8(HDA_RIRBCTL, 0x02);
        wr32(HDA_GCTL, rd32(HDA_GCTL) | GCTL_UNSOL);
        return true;
    }

    // ------------------------------------------------------------------
    // Playback
    // ------------------------------------------------------------------

    static void sd_reset(uint32_t stream)
    {
        sd_wr32(stream, SD_CTL, SD_CTL_SRST);
        for (uint32_t i = 0; i < 1000 && (sd_rd32(stream, SD_CTL) & SD_CTL_SRST); ++i)
        {
            Timer::sleep(1);
        }
        sd_wr32(stream, SD_CTL, 0);
        for (uint32_t i = 0; i < 1000 && (sd_rd32(stream, SD_CTL) & SD_CTL_SRST); ++i)
        {
            Timer::sleep(1);
        }
    }

    static void stop_stream()
    {
        if (mmio == nullptr)
        {
            return;
        }
        // Clear RUN but keep the stream tag: controllers report the stopped
        // stream number to codecs, and a zeroed tag notifies the wrong stream.
        sd_wr32(out_stream, SD_CTL, (stream_tag << 20) | SD_CTL_IOCE);
        sd_wr8(out_stream, SD_STS, SD_STS_BCIS);
    }

    bool play_chunk(const int16_t* samples, uint32_t frames)
    {
        if (mmio == nullptr || dac_codec < 0 || samples == nullptr || frames == 0)
        {
            return false;
        }

        const uint32_t bytes = frames * 4; // stereo 16-bit
        if (bytes > PLAY_CHUNK_BYTES)
        {
            return false;
        }

        // Allocate one physically-addressable page per BDL entry.
        uint64_t pages[PLAY_PAGES];
        uint64_t page_count = (bytes + 4095) / 4096;
        for (uint64_t i = 0; i < page_count; ++i)
        {
            pages[i] = Memory::pmm::alloc_page();
            if (pages[i] == 0)
            {
                for (uint64_t j = 0; j < i; ++j)
                {
                    Memory::pmm::free_page(pages[j]);
                }
                return false;
            }
        }

        // BDL descriptor table (one page).
        const uint64_t bdl_phys = Memory::pmm::alloc_page();
        if (bdl_phys == 0)
        {
            for (uint64_t j = 0; j < page_count; ++j)
            {
                Memory::pmm::free_page(pages[j]);
            }
            return false;
        }

        // Fill data pages and the BDL.
        const uint8_t* src = reinterpret_cast<const uint8_t*>(samples);
        volatile uint8_t* bdl = reinterpret_cast<volatile uint8_t*>(phys_to_virt(bdl_phys));
        Memory::memset(const_cast<uint8_t*>(bdl), 0, 4096);

        uint32_t offset = 0;
        for (uint64_t i = 0; i < page_count; ++i)
        {
            volatile uint8_t* dst = reinterpret_cast<volatile uint8_t*>(phys_to_virt(pages[i]));
            const uint32_t chunk = bytes - offset < 4096 ? bytes - offset : 4096;
            for (uint32_t b = 0; b < chunk; ++b)
            {
                dst[b] = src[offset + b];
            }

            volatile uint32_t* entry = reinterpret_cast<volatile uint32_t*>(bdl + i * 16);
            entry[0] = static_cast<uint32_t>(pages[i]);
            entry[1] = static_cast<uint32_t>(pages[i] >> 32);
            entry[2] = chunk;
            // IOC (bit0) must be set only on the last entry: controllers
            // raise buffer-completion as soon as any IOC entry is consumed,
            // so flagging every entry would end each chunk after the first
            // page and skip most of the audio. Bits 31:1 are reserved and
            // must stay zero (stricter controllers reject non-zero values).
            entry[3] = (i == page_count - 1) ? 0x1u : 0u;
            offset += chunk;
        }

        static bool stream_reset_done = false;
        if (!stream_reset_done)
        {
            sd_reset(out_stream);
            stream_reset_done = true;
        }
        sd_wr8(out_stream, SD_STS, SD_STS_BCIS);
        sd_wr32(out_stream, SD_BDLPL, static_cast<uint32_t>(bdl_phys));
        sd_wr32(out_stream, SD_BDPU, static_cast<uint32_t>(bdl_phys >> 32));
        sd_wr32(out_stream, SD_CBL, bytes);
        sd_wr16(out_stream, SD_LVI, static_cast<uint16_t>(page_count - 1));
        sd_wr16(out_stream, SD_FORMAT, stream_format);

        // Keep the whole codec path powered: any widget on the pin->DAC route
        // (mixers included) may drop to D3 when idle and then stop pulling
        // stream data (RUN stays set, no BCIS ever).
        Codec& codec = codecs[dac_codec];
        for (uint8_t i = 0; i < codec.path_len; ++i)
        {
            set_verb(codec.addr, codec.path_nids[i], V_SET_POWER_STATE, PWRST_D0, false);
        }
        set_verb(codec.addr, dac_nid, V_SET_STREAM_ID, (stream_tag << 4) | 0, false);
        set_verb(codec.addr, dac_nid, V_SET_STREAM_FORMAT, stream_format, true);

        sd_wr32(out_stream, SD_CTL, (stream_tag << 20) | SD_CTL_IOCE | SD_CTL_RUN);

        // Wait for buffer completion: SD_STS.BCIS (set by the IOC flag on the
        // last BDL entry), the stream leaving RUN state, or the LPIB position
        // wrapping/passing the buffer length. The LPIB checks keep playback
        // moving on controllers that never raise BCIS (seen on VirtualBox).
        bool done = false;
        uint32_t prev_lplib = 0;
        for (uint32_t i = 0; i < 8000 && !done; ++i)
        {
            const uint8_t sts = static_cast<uint8_t>(rd8(sd_base(out_stream) + SD_STS));
            const uint32_t ctl = sd_rd32(out_stream, SD_CTL);
            const uint32_t lpib = sd_rd32(out_stream, SD_LPIB);
            // LPIB is only trusted after RUN has had a moment to reset it;
            // a stale value from the previous chunk must not end this one.
            const bool lpib_done = i > 8 &&
                (lpib >= bytes || (prev_lplib != 0 && lpib < prev_lplib));
            if ((sts & SD_STS_BCIS) != 0 || (ctl & SD_CTL_RUN) == 0 || lpib_done)
            {
                done = true;
            }
            prev_lplib = lpib;
            if (i % 4 == 0)
            {
                Timer::sleep(1);
            }
        }
        if (!done)
        {
            // DMA stalled mid-stream (seen intermittently when a codec widget
            // powers down). Reset the stream descriptor and retry once.
            Uart::puts("[HDA] stream timeout, resetting and retrying\n");
            stop_stream();
            sd_reset(out_stream);
            sd_wr8(out_stream, SD_STS, SD_STS_BCIS);
            sd_wr32(out_stream, SD_BDLPL, static_cast<uint32_t>(bdl_phys));
            sd_wr32(out_stream, SD_BDPU, static_cast<uint32_t>(bdl_phys >> 32));
            sd_wr32(out_stream, SD_CBL, bytes);
            sd_wr16(out_stream, SD_LVI, static_cast<uint16_t>(page_count - 1));
            sd_wr16(out_stream, SD_FORMAT, stream_format);
            for (uint8_t i = 0; i < codec.path_len; ++i)
            {
                set_verb(codec.addr, codec.path_nids[i], V_SET_POWER_STATE, PWRST_D0, false);
            }
            set_verb(codec.addr, dac_nid, V_SET_STREAM_ID, (stream_tag << 4) | 0, false);
            set_verb(codec.addr, dac_nid, V_SET_STREAM_FORMAT, stream_format, true);
            sd_wr32(out_stream, SD_CTL, (stream_tag << 20) | SD_CTL_IOCE | SD_CTL_RUN);

            uint32_t prev_lplib = 0;
            for (uint32_t i = 0; i < 8000 && !done; ++i)
            {
                const uint8_t sts = static_cast<uint8_t>(rd8(sd_base(out_stream) + SD_STS));
                const uint32_t ctl = sd_rd32(out_stream, SD_CTL);
                const uint32_t lpib = sd_rd32(out_stream, SD_LPIB);
                const bool lpib_done = i > 8 &&
                    (lpib >= bytes || (prev_lplib != 0 && lpib < prev_lplib));
                if ((sts & SD_STS_BCIS) != 0 || (ctl & SD_CTL_RUN) == 0 || lpib_done)
                {
                    done = true;
                }
                prev_lplib = lpib;
                if (i % 4 == 0)
                {
                    Timer::sleep(1);
                }
            }
            if (!done)
            {
                Uart::puts("[HDA] stream timeout, sts=");
                Uart::puthex(rd8(sd_base(out_stream) + SD_STS));
                Uart::puts(" ctl=");
                Uart::puthex(sd_rd32(out_stream, SD_CTL));
                Uart::puts("\n");
            }
        }

        // Let the FIFO drain briefly, then stop the stream. Kept short so the
        // gap before the next chunk stays small on emulated controllers.
        Timer::sleep(5);
        stop_stream();

        for (uint64_t i = 0; i < page_count; ++i)
        {
            Memory::pmm::free_page(pages[i]);
        }
        Memory::pmm::free_page(bdl_phys);

        return done;
    }

    void stop()
    {
        stop_stream();
    }

    bool set_volume(uint8_t percent)
    {
        if (percent > 100 || dac_codec < 0)
        {
            return false;
        }
        volume_gain = static_cast<uint8_t>(percent * 127 / 100);
        // Re-apply to the DAC immediately.
        Codec& codec = codecs[dac_codec];
        unmute_widget(codec.addr, dac_nid);
        return true;
    }

    // ------------------------------------------------------------------
    // Init
    // ------------------------------------------------------------------

    bool init()
    {
        // Find an HDA function: class 0x04 (multimedia), subclass 0x03.
        const Pci::DeviceInfo* dev = nullptr;
        for (int i = 0; i < Pci::device_count(); ++i)
        {
            const Pci::DeviceInfo* candidate = Pci::device(i);
            if (candidate != nullptr && candidate->class_code == 0x04 &&
                candidate->subclass == 0x03)
            {
                dev = candidate;
                break;
            }
        }
        if (dev == nullptr)
        {
            return false;
        }

        Pci::enable_device(*dev);

        // Decode BAR0 (memory mapped registers).
        uint64_t bar0 = dev->bar[0];
        if ((bar0 & 1) != 0)
        {
            Uart::puts("[HDA] BAR0 is an I/O BAR, unsupported\n");
            return false;
        }
        const uint32_t bar_type = static_cast<uint32_t>((bar0 >> 1) & 0x3);
        uint64_t phys = bar0 & ~0xFULL;
        if (bar_type == 0x2)
        {
            phys |= static_cast<uint64_t>(dev->bar[1]) << 32;
        }
        if (phys == 0)
        {
            return false;
        }

        if (!map_mmio(phys))
        {
            Uart::puts("[HDA] Failed to map MMIO registers\n");
            return false;
        }

        Uart::puts("[HDA] Controller found, resetting\n");
        log(INFO, "HDA", "Controller found, resetting");

        // 16-bit stereo at 48 kHz: bits=01<<4, channels-1=1.
        stream_format = static_cast<uint16_t>((1u << 4) | 1u);

        reset_controller();

        if (!alloc_corb_rirb())
        {
            Uart::puts("[HDA] CORB/RIRB allocation failed\n");
            return false;
        }

        // STATESTS bits are codec state-change events, not a presence mask;
        // probe every address and keep the ones that answer verbs.

        // Detect command transport before probing codecs: some controllers
        // (QEMU ich9) only answer on the immediate interface, others (older
        // ICH) only on CORB/RIRB.
        const uint32_t vid_imm = verb_imm(make_verb12(0, 0, V_GET_PARAM, PAR_VENDOR_ID));
        if (vid_imm != 0 && vid_imm != 0xffffffff)
        {
            use_imm = true;
            Uart::puts("[HDA] Using immediate command interface\n");
        }
        else
        {
            use_imm = false;
            const uint32_t vid_corb = verb_corb(make_verb12(0, 0, V_GET_PARAM, PAR_VENDOR_ID));
            if (vid_corb == 0 || vid_corb == 0xffffffff)
            {
                Uart::puts("[HDA] Codec did not answer verbs\n");
                return false;
            }
            Uart::puts("[HDA] Using CORB/RIRB command rings\n");
        }

        codec_count = 0;
        for (uint16_t addr = 0; addr < 16; ++addr)
        {
            const uint32_t probe = get_param(static_cast<uint8_t>(addr), 0, PAR_VENDOR_ID);
            if (probe == 0 || probe == 0xffffffff)
            {
                continue;
            }
            if (codec_count >= MAX_CODECS)
            {
                break;
            }
            Codec& codec = codecs[codec_count];
            Memory::memset(&codec, 0, sizeof(codec));
            codec.addr = addr;
            codec_count++;
            Uart::puts("[HDA] Codec ");
            Uart::puthex(probe);
            Uart::puts(" at address ");
            Uart::putdec(addr);
            Uart::puts("\n");
        }

        if (codec_count == 0)
        {
            Uart::puts("[HDA] No codecs responded\n");
            return false;
        }

        // Parse widgets and configure the first codec with a DAC+pin path.
        for (int c = 0; c < codec_count; ++c)
        {
            parse_codec(codecs[c]);
            if (setup_codec(codecs[c]))
            {
                dac_codec = c;
                dac_nid = static_cast<uint16_t>(codecs[c].dac_nid);
                break;
            }
        }

        if (dac_codec < 0)
        {
            Uart::puts("[HDA] No codec with an output path found\n");
            return false;
        }

        // Pick the first output stream descriptor.
        const uint32_t gcap = rd32(HDA_GCAP);
        const uint32_t iss = (gcap >> 8) & 0xf;
        const uint32_t oss = (gcap >> 12) & 0xf;
        if (oss == 0)
        {
            Uart::puts("[HDA] Controller has no output streams\n");
            return false;
        }
        out_stream = iss; // input SDs come first, then output SDs

        Uart::puts("[HDA] Ready: codec ");
        Uart::putdec(dac_codec);
        Uart::puts(" DAC nid ");
        Uart::puthex(dac_nid);
        Uart::puts(" stream ");
        Uart::putdec(out_stream);
        Uart::puts("\n");
        log(INFO, "HDA", "Controller and codec initialized");
        return true;
    }
}
