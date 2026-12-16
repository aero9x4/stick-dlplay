// ds_host — Nintendo DS Download Play host on the StickS3.
// Milestone 5: multi-demo menu. A KDS1 archive of demos lives in the `demos` data
// partition; BtnA (or serial 'n') cycles which one is beacons + served.
// Protocol: GBATEK + DSWifi DL (dlplay_protocol.c).

#include <M5Unified.h>
#include <WiFi.h>
#include "esp_wifi.h"
#include "esp_err.h"
#include "esp_partition.h"
#include "soc/rtc_cntl_reg.h"

extern "C" int ieee80211_raw_frame_sanity_check(int32_t arg, int32_t arg2, int32_t arg3) { return 0; }

enum Stage { ST_NONE = 0, ST_CONNECTED, ST_REQ_ACCEPTED, ST_WAIT_TO_SEND, ST_SEND_PROCEED,
             ST_COMPLETE, ST_BOOT_REQUEST, ST_SESSION_END };

// Nintendo OUI — fake host radio
static uint8_t host_mac[6] = {0x00, 0x09, 0xBF, 0x12, 0x34, 0x56};
static uint32_t GAME_ID = 0x0040A57E;
static uint16_t g_stream = 0x1234;
static uint8_t  g_channel = 7;
static uint16_t g_seq = 0;
static uint32_t g_beacons = 0;
static uint8_t  g_snip = 0;
static uint8_t  g_sess = 0;
static uint32_t g_auth_reqs = 0, g_assoc_reqs = 0;

static inline void put16(uint8_t *p, uint16_t v) { p[0] = v & 0xFF; p[1] = v >> 8; }
static inline void put32(uint8_t *p, uint32_t v) { p[0]=v&0xFF; p[1]=(v>>8)&0xFF; p[2]=(v>>16)&0xFF; p[3]=(v>>24)&0xFF; }
static inline uint32_t rd32(const uint8_t *p) { return p[0] | (p[1]<<8) | (p[2]<<16) | ((uint32_t)p[3]<<24); }

// ---------------------------------------------------------------- demo archive (KDS1)

struct Demo { char name[24]; uint32_t off; uint32_t size; };
static Demo g_demos[8];
static int g_ndemos = 0;
static int g_sel = 0;
static uint32_t g_base = 0;                     // offset of selected demo inside the partition
static const esp_partition_t *g_part = nullptr;

// per-demo advertisement snippets, built at runtime from the demo's own banner
static uint8_t  g_snips[10][0x62];
static const uint16_t g_snip_len[10] = {0x62,0x62,0x62,0x62,0x62,0x62,0x62,0x62,0x48,0x48};

static uint8_t  g_rsa[0x88];
static uint32_t g_used_size = 0;
static uint8_t  g_hdr[0x160];
struct Seg { uint32_t off, size, first_block, blocks; };
static Seg g_seg[3];
static uint32_t g_total_blocks = 0;
static const uint32_t BLOCK_SIZE = 504;      // 0x1FE - 6

static bool archive_open() {
  g_part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "demos");
  if (!g_part) { Serial.println("[arc] no 'demos' partition"); return false; }
  uint8_t h[8];
  esp_partition_read(g_part, 0, h, 8);
  if (memcmp(h, "KDS1", 4) != 0) { Serial.println("[arc] bad magic"); return false; }
  g_ndemos = rd32(h + 4);
  if (g_ndemos < 1) return false;
  if (g_ndemos > 8) g_ndemos = 8;
  for (int i = 0; i < g_ndemos; i++) {
    uint8_t e[32];
    esp_partition_read(g_part, 8 + i * 32, e, 32);
    memcpy(g_demos[i].name, e, 24);
    g_demos[i].name[23] = 0;
    g_demos[i].off = rd32(e + 24);
    g_demos[i].size = rd32(e + 28);
  }
  Serial.printf("[arc] %d demos\n", g_ndemos);
  return true;
}

static bool build_snippets(uint32_t base) {
  uint8_t d[0x372];
  memset(d, 0, sizeof(d));
  d[0x220] = 0x00;                 // favourite colour
  d[0x221] = 4;                    // username "kuma"
  d[0x222]='k'; d[0x223]=0; d[0x224]='u'; d[0x225]=0;
  d[0x226]='m'; d[0x227]=0; d[0x228]='a'; d[0x229]=0;
  d[0x236] = 1;                    // max players incl. host

  uint8_t t[4];
  esp_partition_read(g_part, base + 0x68, t, 4);
  uint32_t icon_off = rd32(t);

  if (icon_off != 0 && base + icon_off + 0xA40 <= g_part->size) {
    uint8_t b[0xA40];
    esp_partition_read(g_part, base + icon_off, b, sizeof(b));
    memcpy(d + 0x000, b + 0x220, 0x20);     // icon palette
    memcpy(d + 0x020, b + 0x020, 0x200);    // icon bitmap
    const uint16_t *title = (const uint16_t *)(b + 0x240);
    int len = 0; while (len < 128 && title[len]) len++;
    uint16_t *nm = (uint16_t *)(d + 0x238);         // game name, 48 u16
    uint16_t *ds = (uint16_t *)(d + 0x298);         // description, 96 u16
    int n1 = 0, nd = 0; bool in_desc = false;
    for (int i = 0; i < len; i++) {
      uint16_t c = title[i];
      if (!in_desc) { if (c == '\n' || c == '\r') { in_desc = true; continue; } if (n1 < 48) nm[n1++] = c; }
      else          { if (c == '\n' || c == '\r') continue; if (nd < 96) ds[nd++] = c; }
    }
  } else {
    // no banner in this image — use the archive label as the game name
    uint16_t *nm = (uint16_t *)(d + 0x238);
    const char *label = g_demos[g_sel].name;
    int i = 0;
    for (; label[i] && i < 47; i++) nm[i] = (unsigned char)label[i];
  }

  for (int i = 0; i < 8; i++) memcpy(g_snips[i], d + i * 0x62, 0x62);
  memcpy(g_snips[8], d + 0x310, 0x48);
  memset(g_snips[9], 0, 0x62);
  return true;
}

static bool rom_init(uint32_t base) {
  g_base = base;
  esp_partition_read(g_part, base, g_hdr, sizeof(g_hdr));
  uint32_t arm9_off = rd32(g_hdr + 0x20), arm9_size = rd32(g_hdr + 0x2C);
  uint32_t arm7_off = rd32(g_hdr + 0x30), arm7_size = rd32(g_hdr + 0x3C);
  g_used_size = rd32(g_hdr + 0x80);
  if (!arm9_size || !arm7_size) { Serial.println("[rom] not a valid nds header"); return false; }
  esp_partition_read(g_part, base + g_used_size, g_rsa, sizeof(g_rsa));
  bool signed_ok = (g_rsa[0]=='a' && g_rsa[1]=='c');

  g_seg[0] = {0, 0x160, 0, 1};
  g_seg[1] = {arm9_off, arm9_size, 1, (arm9_size + BLOCK_SIZE - 1) / BLOCK_SIZE};
  g_seg[2] = {arm7_off, arm7_size, 1 + g_seg[1].blocks, (arm7_size + BLOCK_SIZE - 1) / BLOCK_SIZE};
  g_total_blocks = 1 + g_seg[1].blocks + g_seg[2].blocks;

  Serial.printf("[rom] arm9 %u@%x arm7 %u@%x used %x sig=%d blocks %lu\n",
                arm9_size, arm9_off, arm7_size, arm7_off, g_used_size, signed_ok,
                (unsigned long)g_total_blocks);
  return signed_ok;
}

static uint32_t rom_read_block(uint32_t block, uint8_t *dst) {
  for (int i = 0; i < 3; i++) {
    if (block >= g_seg[i].first_block && block < g_seg[i].first_block + g_seg[i].blocks) {
      uint32_t idx = block - g_seg[i].first_block;
      uint32_t rem = g_seg[i].size - idx * BLOCK_SIZE;
      uint32_t n = rem < BLOCK_SIZE ? rem : BLOCK_SIZE;
      esp_partition_read(g_part, g_base + g_seg[i].off + idx * BLOCK_SIZE, dst, n);
      return n;
    }
  }
  return 0;
}

// ---------------------------------------------------------------- beacon

static void build_dd_ie(uint8_t *b, uint8_t snip) {
  memset(b, 0, 0x88);
  b[0]=0x00; b[1]=0x09; b[2]=0xBF; b[3]=0x00;     // OUI
  put16(b+4, 0x000A);                              // stepping offset
  put16(b+6, 0x0000);                              // lcd video sync
  put32(b+8, 0x00400001);                          // fixed id
  put32(b+12, GAME_ID);
  put16(b+16, g_stream);
  b[18] = 0x70;
  b[19] = 0x0B;                                    // beacon type: multiboot
  put16(b+20, 0x01FE);                             // cmd data size
  put16(b+22, 0x0008);                             // reply data size

  uint8_t *blk = b + 24;
  put32(blk+0, GAME_ID);
  blk[4] = (snip == 9) ? 0x02 : 0x00;
  blk[5] = g_sess;                                 // session number (bump = client re-reads the record)
  blk[6] = 0x01;
  blk[7] = snip;
  blk[10] = (snip == 9) ? 0x01 : snip;
  blk[11] = 0x09;
  if (snip == 9) put16(blk+12, 0x0001);
  else           put16(blk+12, g_snip_len[snip]);
  memcpy(blk+14, g_snips[snip], g_snip_len[snip]);

  uint32_t sum = 0;
  for (int i = 0x0A; i < 0x70; i += 2) sum += blk[i] | (blk[i+1] << 8);
  sum = ~(sum + (sum >> 16)) & 0xFFFF;
  put16(blk+8, (uint16_t)sum);
}

static size_t build_beacon(uint8_t *f, uint8_t snip) {
  uint8_t *p = f;
  p[0]=0x80; p[1]=0x00;
  put16(p+2, 0x0000);
  memset(p+4, 0xFF, 6);
  memcpy(p+10, host_mac, 6);
  memcpy(p+16, host_mac, 6);
  p[22] = (g_seq & 0x0F) << 4;
  p[23] = (g_seq >> 4) & 0xFF;
  uint64_t ts = (uint64_t)esp_timer_get_time();
  for (int i = 0; i < 8; i++) p[24+i] = (ts >> (8*i)) & 0xFF;
  put16(p+32, 0x0064);
  put16(p+34, 0x0021);

  uint8_t *q = p + 36;
  q[0]=0x01; q[1]=0x02; q[2]=0x82; q[3]=0x84; q += 4;
  q[0]=0x03; q[1]=0x01; q[2]=g_channel; q += 3;
  q[0]=0x05; q[1]=0x05; q[2]=0x00; q[3]=0x02; q[4]=0; q[5]=0; q[6]=0; q += 7;
  q[0]=0xDD; q[1]=0x88;
  build_dd_ie(q+2, snip);
  q += 2 + 0x88;
  return q - p;
}

// ---------------------------------------------------------------- CMD frames to the DS

static uint8_t g_packnum = 0;
static uint8_t g_tx[700];
static uint8_t g_payload[0x200];
static uint8_t g_fileinfo[0xEA];
static bool    g_fileinfo_ready = false;

static const uint32_t DLPLAY_HEADER_DEST = 0x027FFE00;
static const uint32_t DLPLAY_ARM7_STAGING_DEST = 0x022C0000;

static void build_fileinfo() {
  memset(g_fileinfo, 0, sizeof(g_fileinfo));
  g_fileinfo[0x00] = 0x03;
  memcpy(g_fileinfo + 0x01, g_hdr + 0x24, 4);    // arm9 entry
  memcpy(g_fileinfo + 0x05, g_hdr + 0x34, 4);    // arm7 entry
  put32(g_fileinfo + 0x0D, DLPLAY_HEADER_DEST);
  put32(g_fileinfo + 0x11, DLPLAY_HEADER_DEST);
  put32(g_fileinfo + 0x15, 0x160);               // header size
  memcpy(g_fileinfo + 0x1D, g_hdr + 0x28, 4);    // arm9 ram addr
  memcpy(g_fileinfo + 0x21, g_hdr + 0x28, 4);
  memcpy(g_fileinfo + 0x25, g_hdr + 0x2C, 4);    // arm9 size
  put32(g_fileinfo + 0x2D, DLPLAY_ARM7_STAGING_DEST);
  memcpy(g_fileinfo + 0x31, g_hdr + 0x38, 4);    // arm7 ram addr
  memcpy(g_fileinfo + 0x35, g_hdr + 0x3C, 4);    // arm7 size
  put32(g_fileinfo + 0x39, 1);
  memcpy(g_fileinfo + 0x3D, g_rsa, 0x88);        // rsa signature
  g_fileinfo_ready = true;
}

// send one CMD frame: 24B ieee header + 2B client_time + 2B client_bits + cmd[]
static esp_err_t tx_cmd(const uint8_t *cmd, size_t cmdlen) {
  uint8_t *p = g_tx;
  p[0] = 0x28; p[1] = 0x02;                       // CF-Poll data, FromDS
  put16(p+2, 0x0200);                             // duration
  p[4]=0x03; p[5]=0x09; p[6]=0xBF; p[7]=0; p[8]=0; p[9]=0;   // DA = cmd mac
  memcpy(p+10, host_mac, 6);                      // BSSID
  memcpy(p+16, host_mac, 6);                      // SA
  p[22] = (g_seq & 0x0F) << 4; p[23] = (g_seq >> 4) & 0xFF; g_seq++;
  put16(p+24, 0x0106);                            // client_time (reply window)
  put16(p+26, 0x0002);                            // client_bits -> client 1
  memcpy(p+28, cmd, cmdlen);
  return esp_wifi_80211_tx(WIFI_IF_STA, p, 28 + cmdlen, false);
}

static size_t mk_cmd(uint8_t *out, uint8_t flags, const uint8_t *pl, size_t plen, bool footer) {
  out[0] = plen / 2;
  out[1] = flags;
  if (plen) memcpy(out + 2, pl, plen);
  size_t n = 2 + plen;
  if (footer) { out[n] = 0x02; out[n+1] = 0x00; n += 2; }
  return n;
}

// ---------------------------------------------------------------- client state machine

static uint8_t  g_req[30];
static uint8_t  g_reqmask = 0;
static uint8_t  g_file_id = 0;
static uint16_t g_next_block = 0;
static uint16_t g_blocks_received = 0;
static uint8_t  g_accept_count = 0, g_boot_accept = 0, g_end_frames = 0;
static uint32_t g_cmds_sent = 0, g_cmd_errs = 0;
static Stage    g_stage = ST_NONE;

static void draw_status();

static const char *st_lbl(int s) {
  switch (s) {
    case ST_NONE: return "none";
    case ST_CONNECTED: return "connected";
    case ST_REQ_ACCEPTED: return "req_ok";
    case ST_WAIT_TO_SEND: return "wait";
    case ST_SEND_PROCEED: return "send";
    case ST_COMPLETE: return "complete";
    case ST_BOOT_REQUEST: return "boot";
    case ST_SESSION_END: return "end";
  }
  return "?";
}

static void reset_transfer() {
  g_reqmask = 0; g_accept_count = 0; g_boot_accept = 0; g_next_block = 0; g_blocks_received = 0;
  g_end_frames = 0; g_fileinfo_ready = false; g_file_id = 0; g_packnum = 0;
  g_stage = ST_NONE;
}

static void set_stage(int s) {
  Serial.printf("[stage] %s -> %s (block %u/%lu, got %u)\n", st_lbl(g_stage), st_lbl((int)s),
                g_next_block, (unsigned long)g_total_blocks, g_blocks_received);
  g_stage = (Stage)s;
}

static void handle_reply(const uint8_t *p, int len, int8_t rssi) {
  // p[0] = reply size, p[1] = port/flags, p[2] = op, p[3..] = args
  if (len < 3) return;
  uint8_t op = p[2];
  const uint8_t *a = p + 2;
  int alen = len - 2;

  switch (op) {
    case 7: { // FILEREQ piece
      if (alen < 8) return;
      uint8_t piece = a[1];
      if (piece < 5) {
        memcpy(g_req + piece * 6, a + 2, 6);
        g_reqmask |= 1 << piece;
        if (g_reqmask == 0x1F && g_stage == ST_CONNECTED) {
          g_file_id = g_req[28] | (g_req[29] << 8);
          Serial.printf("[rx] request: game_id=%08x name_len=%u file_id=%u\n",
                        (unsigned)rd32(g_req), g_req[5], g_file_id);
          set_stage(ST_REQ_ACCEPTED);
        }
      }
    } break;
    case 8: // ACCEPT_FILEINFO
      g_accept_count++;
      Serial.printf("[rx] accept fileinfo #%u\n", g_accept_count);
      if (g_stage == ST_REQ_ACCEPTED) set_stage(ST_WAIT_TO_SEND);
      else if (g_stage == ST_WAIT_TO_SEND) { g_next_block = 0; set_stage(ST_SEND_PROCEED); }
      break;
    case 9: { // CONTINUE
      if (alen >= 5) {
        uint16_t req = a[1] | (a[2] << 8);
        uint16_t got = a[3] | (a[4] << 8);
        g_next_block = req; g_blocks_received = got;
        if ((got % 500) == 0 || req + 1 >= g_total_blocks)
          Serial.printf("[rx] continue: next %u received %u\n", req, got);
        if (g_stage == ST_WAIT_TO_SEND) set_stage(ST_SEND_PROCEED);
      }
    } break;
    case 10: // STOPREQ (all blocks received)
      Serial.println("[rx] stopreq");
      if (g_stage == ST_SEND_PROCEED) set_stage(ST_COMPLETE);
      else if (g_stage == ST_COMPLETE) { g_boot_accept = 0; set_stage(ST_BOOT_REQUEST); }
      break;
    case 11: // BOOTREQ_ACCEPTED
      g_boot_accept++;
      Serial.printf("[rx] bootreq accepted #%u\n", g_boot_accept);
      if (g_stage == ST_BOOT_REQUEST && g_boot_accept >= 4) set_stage(ST_SESSION_END);
      break;
    case 0: break;  // dummy, normal
    default:
      Serial.printf("[rx] op %u len %d\n", op, alen);
  }
}

static void send_next_cmd() {
  if (g_stage == ST_NONE) return;
  uint8_t cmd[700];
  size_t n = 0;
  const uint8_t *pl = nullptr;
  size_t plen = 0;
  uint8_t flags = 0x11;      // port 1 (boot) | has footer
  bool footer = true;

  switch (g_stage) {
    case ST_CONNECTED:
      memset(g_payload, 0, 6); g_payload[0] = 0x01; pl = g_payload; plen = 6;   // SENDSTART
      break;
    case ST_REQ_ACCEPTED:
    case ST_WAIT_TO_SEND:
      if (!g_fileinfo_ready) build_fileinfo();
      g_fileinfo[0xE5] = g_packnum++; pl = g_fileinfo; plen = 0xEA;            // FILEINFO
      break;
    case ST_SEND_PROCEED:
      if (g_next_block >= g_total_blocks) {
        memset(g_payload, 0, 6); g_payload[0] = 0x00; pl = g_payload; plen = 6;
      } else {
        static uint8_t blk[BLOCK_SIZE];
        uint32_t bs = rom_read_block(g_next_block, blk);
        memset(g_payload, 0, 6);
        g_payload[0] = 0x04;                    // DATA
        g_payload[1] = g_file_id & 0xFF;
        g_payload[2] = 0x00;
        g_payload[3] = g_next_block & 0xFF;
        g_payload[4] = (g_next_block >> 8) & 0xFF;
        memcpy(g_payload + 5, blk, bs);
        g_payload[5 + bs] = g_packnum++;
        pl = g_payload; plen = 5 + bs + 1;
      }
      break;
    case ST_COMPLETE:
      memset(g_payload, 0, 6); g_payload[0] = 0x00; pl = g_payload; plen = 6;
      break;
    case ST_BOOT_REQUEST:
      memset(g_payload, 0, 6); g_payload[0] = 0x05; pl = g_payload; plen = 6;  // BOOTREQ
      break;
    case ST_SESSION_END:
      cmd[0] = 0; cmd[1] = 0; n = 2; footer = false; flags = 0; pl = nullptr; plen = 0;
      break;
    default: return;
  }

  if (g_stage != ST_SESSION_END) n = mk_cmd(cmd, flags, pl, plen, footer);

  esp_err_t e = tx_cmd(cmd, n);
  if (e != ESP_OK) {
    g_cmd_errs++;
    if (g_cmd_errs < 10) Serial.printf("[tx] cmd err %d\n", (int)e);
  } else {
    g_cmds_sent++;
  }
}

// ---------------------------------------------------------------- RX: mgmt + reply frames

struct RxFrame { uint8_t data[72]; uint16_t len; uint8_t kind; int8_t rssi; };
static RxFrame g_rxq[16];
static volatile uint8_t g_rx_head = 0, g_rx_tail = 0;

static void IRAM_ATTR sniffer_cb(void *buf, wifi_promiscuous_pkt_type_t type) {
  const wifi_promiscuous_pkt_t *pkt = (const wifi_promiscuous_pkt_t *)buf;
  const uint8_t *p = pkt->payload;
  int len = pkt->rx_ctrl.sig_len;
  uint8_t kind; const uint8_t *src; int srclen;

  if (type == WIFI_PKT_MGMT) {
    if (len < 28) return;
    uint8_t sub = (p[0] >> 4) & 0x0F;
    if (sub == 11) kind = 1;
    else if (sub == 0) kind = 2;
    else return;
    src = p; srclen = len;
  } else if (type == WIFI_PKT_DATA) {
    if (len < 32) return;
    { uint16_t fc = p[0] | (p[1] << 8);
      if ((fc & 0x03FC) != 0x0118) return; }                  // data CF-Ack, ToDS (ignores the pwr-mgmt bit the ds sets)
    if (p[16] != 0x03 || p[17] != 0x09 || p[18] != 0xBF ||
        p[19] != 0x00 || p[20] != 0x00 || p[21] != 0x10) return;   // addr3 = reply mac
    if (memcmp(p + 4, host_mac, 6) != 0) return;              // addr1 = us
    kind = 3; src = p + 24; srclen = len - 24;
  } else return;

  uint8_t next = (g_rx_head + 1) & 15;
  if (next == g_rx_tail) return;
  RxFrame *f = &g_rxq[g_rx_head];
  f->len = (srclen > (int)sizeof(f->data)) ? sizeof(f->data) : srclen;
  memcpy(f->data, src, f->len);
  f->kind = kind;
  f->rssi = pkt->rx_ctrl.rssi;
  g_rx_head = next;
}

static size_t build_auth_resp(uint8_t *f, const uint8_t *peer) {
  uint8_t *p = f;
  p[0]=0xB0; p[1]=0x00;
  put16(p+2, 0x0000);
  memcpy(p+4, peer, 6);
  memcpy(p+10, host_mac, 6);
  memcpy(p+16, host_mac, 6);
  p[22] = (g_seq & 0x0F) << 4; p[23] = (g_seq >> 4) & 0xFF; g_seq++;
  put16(p+24, 0x0000);
  put16(p+26, 0x0002);
  put16(p+28, 0x0000);
  return 30;
}

static size_t build_assoc_resp(uint8_t *f, const uint8_t *peer, uint16_t cap) {
  uint8_t *p = f;
  p[0]=0x10; p[1]=0x00;
  put16(p+2, 0x0000);
  memcpy(p+4, peer, 6);
  memcpy(p+10, host_mac, 6);
  memcpy(p+16, host_mac, 6);
  p[22] = (g_seq & 0x0F) << 4; p[23] = (g_seq >> 4) & 0xFF; g_seq++;
  put16(p+24, cap);
  put16(p+26, 0x0000);
  put16(p+28, 0xC001);
  p[30]=0x01; p[31]=0x02; p[32]=0x82; p[33]=0x84;
  return 34;
}

static void handle_rx() {
  while (g_rx_tail != g_rx_head) {
    RxFrame *f = &g_rxq[g_rx_tail];
    const uint8_t *p = f->data;
    if (f->kind == 3) {
      handle_reply(p, f->len, f->rssi);
    } else if (f->kind == 1) {
      uint16_t aseq = p[26] | (p[27] << 8);
      g_auth_reqs++;
      Serial.printf("[rx] AUTH req seq=%u rssi=%d\n", aseq, f->rssi);
      if (aseq == 1) {
        uint8_t r[64]; size_t n = build_auth_resp(r, p + 10);
        esp_err_t e = esp_wifi_80211_tx(WIFI_IF_STA, r, n, false);
        Serial.printf("[tx] AUTH resp -> %d\n", (int)e);
      }
    } else if (f->kind == 2) {
      uint16_t cap = p[24] | (p[25] << 8);
      g_assoc_reqs++;
      Serial.printf("[rx] ASSOC req rssi=%d cap=%04x\n", f->rssi, cap);
      uint8_t r[64]; size_t n = build_assoc_resp(r, p + 10, cap);
      esp_err_t e = esp_wifi_80211_tx(WIFI_IF_STA, r, n, false);
      Serial.printf("[tx] ASSOC resp -> %d\n", (int)e);
      reset_transfer();
      set_stage(ST_CONNECTED);
    }
    g_rx_tail = (g_rx_tail + 1) & 15;
  }
}

// ---------------------------------------------------------------- menu / display

static void select_demo(int idx) {
  if (g_ndemos == 0) return;
  g_sel = (idx % g_ndemos + g_ndemos) % g_ndemos;
  reset_transfer();
  g_sess++;
  g_snip = 0;
  build_snippets(g_demos[g_sel].off);
  rom_init(g_demos[g_sel].off);
  Serial.printf("[menu] %d/%d %s blocks=%lu\n", g_sel + 1, g_ndemos, g_demos[g_sel].name,
                (unsigned long)g_total_blocks);
  draw_status();
}

static void draw_status() {
  auto &d = M5.Display;
  d.fillScreen(TFT_BLACK);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  d.setTextDatum(top_left);
  d.setFont(&fonts::FreeSans9pt7b);
  d.drawString("ds host", 4, 4);
  d.setTextColor(TFT_CYAN, TFT_BLACK);
  d.drawString(g_ndemos ? g_demos[g_sel].name : "(no demos)", 4, 24);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  char buf[40];
  snprintf(buf, sizeof(buf), "%d/%d   ch %u", g_sel + 1, g_ndemos, g_channel);
  d.drawString(buf, 4, 44);
  snprintf(buf, sizeof(buf), "%s", st_lbl(g_stage));
  d.setTextColor(TFT_GREEN, TFT_BLACK);
  d.drawString(buf, 4, 66);
  d.setTextColor(TFT_WHITE, TFT_BLACK);
  snprintf(buf, sizeof(buf), "blk %u/%lu", g_next_block, (unsigned long)g_total_blocks);
  d.drawString(buf, 4, 88);
  d.setTextColor(TFT_DARKGREY, TFT_BLACK);
  d.setFont(&fonts::Font0);
  d.drawString("A = next demo", 4, 116);
}

// ---------------------------------------------------------------- setup / loop

void setup() {
  auto cfg = M5.config(); M5.begin(cfg);
  Serial.begin(115200);
  delay(200);
  Serial.println("[boot] ds_host multi-demo");

  archive_open();
  if (g_ndemos) select_demo(0);

  WiFi.mode(WIFI_STA);
  delay(100);
  esp_err_t e1 = esp_wifi_set_mac(WIFI_IF_STA, host_mac);
  esp_err_t er = esp_wifi_config_80211_tx_rate(WIFI_IF_STA, WIFI_PHY_RATE_2M_S);
  esp_err_t e2 = esp_wifi_set_channel(g_channel, WIFI_SECOND_CHAN_NONE);
  esp_err_t e3 = esp_wifi_start();
  Serial.printf("[boot] mac=%d ch=%d start=%d mode=%d rate2m=%d\n", (int)e1, (int)e2, (int)e3, (int)(WiFi.getMode()), (int)er);

  wifi_promiscuous_filter_t filt = {};
  filt.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  esp_wifi_set_promiscuous_filter(&filt);
  esp_wifi_set_promiscuous_rx_cb(sniffer_cb);
  esp_err_t e4 = esp_wifi_set_promiscuous(true);
  Serial.printf("[boot] promisc=%d\n", (int)e4);

  draw_status();
}

void loop() {
  M5.update();
  handle_rx();

  if (M5.BtnA.wasClicked() && g_ndemos > 1) {
    select_demo(g_sel + 1);
    delay(200);           // debounce / let the ds notice the new record
  }

  static uint32_t last_beacon = 0;
  if (millis() - last_beacon >= 100) {
    last_beacon = millis();
    uint8_t f[256];
    size_t n = build_beacon(f, g_snip);
    esp_err_t e = esp_wifi_80211_tx(WIFI_IF_STA, f, n, false);
    if (e != ESP_OK) Serial.printf("[tx] beacon err %d\n", (int)e);
    g_seq++;
    g_beacons++;
    g_snip = (g_snip + 1) % 10;
    if (g_beacons % 10 == 0 && g_stage == ST_NONE) draw_status();
  }

  static uint32_t last_cmd = 0;
  if (g_stage != ST_NONE && g_stage != ST_SESSION_END && millis() - last_cmd >= 4) {
    last_cmd = millis();
    send_next_cmd();
    if (g_stage == ST_SEND_PROCEED && (g_cmds_sent % 200) == 0) draw_status();
  }
  if (g_stage == ST_SESSION_END) {
    static uint32_t last_end = 0;
    if (millis() - last_end >= 4 && g_end_frames < 8) {
      last_end = millis();
      g_end_frames++;
      send_next_cmd();
      if (g_end_frames == 8) { Serial.println("[stage] session done"); draw_status(); }
    }
  }

  if (Serial.available()) {
    int c = Serial.read();
    if (c == '1') { g_channel = 1;  esp_wifi_set_channel(g_channel, WIFI_SECOND_CHAN_NONE); draw_status(); }
    if (c == '7') { g_channel = 7;  esp_wifi_set_channel(g_channel, WIFI_SECOND_CHAN_NONE); draw_status(); }
    if (c == '3') { g_channel = 13; esp_wifi_set_channel(g_channel, WIFI_SECOND_CHAN_NONE); draw_status(); }
    if (c == 'r') { reset_transfer(); Serial.println("[cli] state reset"); draw_status(); }
    if (c == 'n') { select_demo(g_sel + 1); }
    if (c == 'p') { select_demo(g_sel - 1); }
    if (c == 'i') { Serial.printf("[info] ch=%u demo=%d/%d(%s) beacons=%lu auth=%lu assoc=%lu stage=%s block=%u/%lu cmds=%lu errs=%lu\n",
                                  g_channel, g_sel + 1, g_ndemos, g_demos[g_sel].name,
                                  (unsigned long)g_beacons, (unsigned long)g_auth_reqs,
                                  (unsigned long)g_assoc_reqs, st_lbl(g_stage), g_next_block,
                                  (unsigned long)g_total_blocks, (unsigned long)g_cmds_sent, (unsigned long)g_cmd_errs); }
    if (c == 'd') { Serial.printf("[dfu] jumping to rom loader\n"); delay(30);
                    REG_WRITE(RTC_CNTL_OPTION1_REG, RTC_CNTL_FORCE_DOWNLOAD_BOOT); esp_restart(); }
  }
  delay(1);
}
