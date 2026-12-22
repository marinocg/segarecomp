#include "cd.h"
#include "internal.h"
#include <string.h>

void sat_cd_power(sat_cd *cd) {
  static const uint16_t signature[4] = {0x43, 0x4442, 0x4c4f, 0x434b}; // "CDBLOCK"
  memset(cd, 0, sizeof *cd);
  memcpy(cd->cr, signature, sizeof signature);
  cd->hirq = cd->mask = 0xffff;
}

int sat_cd_tracks(sat_cd *cd, const sat_track *tracks, unsigned count, unsigned leadout) {
  if (!tracks || !count || count > 99 || !cd->disc || !cd->sectors || cd->sectors > 449849 ||
      tracks[0].index0 != 150 || tracks[0].index1 != 150 || leadout > 449999 || cd->buffered ||
      cd->due || cd->index)
    return 0;
  for (unsigned i = 0; i < count; i++) {
    unsigned end = i + 1 < count ? tracks[i + 1].index0 : leadout;
    if (tracks[i].index0 > tracks[i].index1 || tracks[i].index1 >= end ||
        (!i && end != cd->sectors + 150))
      return 0;
  }
  memcpy(cd->tracks, tracks, count * sizeof *tracks);
  cd->track_count = count;
  cd->leadout = leadout;
  cd->fad = 150;
  return 1;
}

static unsigned track_at(const sat_cd *cd, unsigned fad) {
  unsigned n = 0;
  while (n + 1 < cd->track_count && cd->tracks[n + 1].index0 <= fad)
    ++n;
  return n;
}

// Explicit device connection selects data-only routing. A matched
// partition can never become an executable overlay, even for the same LBA.
static sh2_stop selector(sat_cd *cd, unsigned last) {
  unsigned n = cd->cr[2] >> 8, op = cd->cr[0] >> 8;
  unsigned arg = cd->cr[0] & 255, value = cd->cr[1];
  if (!cd->disc || cd->buffered || (cd->cr[2] & 255 && op != 0x40 && op != 0x42))
    return SH2_BUS_ERROR;
  if (op == 0x30 && n == 255 && !arg && !value && !last) {
    cd->connected = 0;
    cd->disconnected = 1;
  } else if (op == 0x48 && !value && !last) {
    // Reset Selector: flags 0xfc clear every partition, filter and connection
    // (as Initialize does) and ignore the partition field, which firmware
    // sets to 0xff; zero flags clear the one partition named by CR3.
    if ((arg & 0xfc) == 0xfc) {
      cd->connected = cd->disconnected = 0;
      memset(cd->partitions, 0, sizeof cd->partitions);
      memset(cd->filters, 0, sizeof cd->filters);
    } else if (!arg && n < SAT_FILTERS)
      memset(cd->partitions + n, 0, sizeof *cd->partitions);
    else
      return SH2_UNSUPPORTED;
  } else {
    if (n >= SAT_FILTERS)
      return SH2_BAD_INPUT;
    sat_filter *f = &cd->filters[n];
    if (op == 0x30 && !arg && !value && !last) {
      cd->connected = 1;
      cd->disconnected = 0;
      cd->first = n;
    } else if (op == 0x40) {
      f->fad = arg * 65536 + value;
      f->length = (cd->cr[2] & 255u) * 65536 + last;
    } else if (op == 0x42) {
      f->expected[0] = (uint8_t)cd->cr[2];
      f->expected[1] = (uint8_t)arg;
      f->expected[2] = (uint8_t)(last >> 8);
      f->expected[3] = (uint8_t)last;
      f->mask[0] = f->mask[1] = 255;
      f->mask[2] = (uint8_t)(value >> 8);
      f->mask[3] = (uint8_t)value;
    } else if (op == 0x44 && !(arg & 32) && !value && !last) {
      if (arg & 128)
        *f = (sat_filter){0};
      else {
        f->range = arg & 64;
        f->mode = arg & 31;
      }
    } else if (op == 0x46 && arg && arg <= 3 && !last) {
      unsigned yes = value >> 8, no = value & 255;
      if ((arg & 1) && yes >= SAT_FILTERS)
        return SH2_BAD_INPUT;
      if ((arg & 2) && no != 255) {
        if (no >= SAT_FILTERS)
          return SH2_BAD_INPUT;
        unsigned next = no;
        for (unsigned hops = 0; next < SAT_FILTERS; ++hops) {
          if (next == n || hops == SAT_FILTERS)
            return SH2_BAD_INPUT;
          if (!cd->filters[next].next)
            break;
          next = cd->filters[next].next - 1;
        }
      }
      if (arg & 1)
        f->partition = yes + 1;
      if (arg & 2)
        f->next = no == 255 ? 0 : no + 1;
    } else if (op == 0x52 && !arg) {
      // Calculate Actual Size of whole cooked sectors, in words.
      if (value == 0xffff || last == 0xffff || !last || value + last > cd->partitions[n].count)
        return SH2_UNSUPPORTED;
      cd->actual = last * 1024u;
    } else if (op == 0x53 && !arg && !value && !last && !(cd->cr[2] & 255)) {
      cd->cr[0] = (uint16_t)(0x0200 | ((cd->actual >> 16) & 255));
      cd->cr[1] = (uint16_t)cd->actual;
      cd->cr[2] = cd->cr[3] = 0;
      cd->hirq = SAT_CMOK;
      cd->index = 0;
      return SH2_OK;
    } else if (op == 0x51 && !arg && !last && !value) {
      cd->cr[0] = 0x0200;
      cd->cr[1] = cd->cr[2] = 0;
      cd->cr[3] = (uint16_t)cd->partitions[n].count;
      cd->hirq = SAT_CMOK | SAT_DRDY;
      cd->index = 0;
      return SH2_OK;
    } else
      return SH2_UNSUPPORTED;
  }
  cd->cr[0] = 0x0200;
  cd->cr[1] = 0x4101;
  cd->cr[2] = 0x0100;
  cd->cr[3] = 150;
  cd->hirq = SAT_CMOK | SAT_ESEL;
  cd->index = 0;
  return SH2_OK;
}

// The CD block has one pool of sector buffers. A partition is an ordered list
// of them, so one long read may use the whole pool.
static unsigned available(const sat_cd *cd) {
  unsigned used = 0;
  for (unsigned i = 0; i < SAT_FILTERS; ++i)
    used += cd->partitions[i].count;
  return used < SAT_DEPTH ? SAT_DEPTH - used : 0;
}

static uint8_t *append(sat_cd *cd, sat_partition *p) {
  uint8_t used[SAT_DEPTH] = {0};
  if (!available(cd))
    return NULL;
  for (unsigned i = 0; i < SAT_FILTERS; ++i)
    for (unsigned j = 0; j < cd->partitions[i].count; ++j)
      used[cd->partitions[i].slot[(cd->partitions[i].front + j) % SAT_DEPTH]] = 1;
  unsigned free = 0;
  while (free < SAT_DEPTH && used[free])
    ++free;
  if (free == SAT_DEPTH)
    return NULL;
  p->slot[(p->front + p->count++) % SAT_DEPTH] = (uint8_t)free;
  return cd->pool[free];
}

static sh2_stop enqueue(sat_cd *cd, sat_partition *p, unsigned fad) {
  uint8_t *buffer = append(cd, p);
  if (!buffer)
    return SH2_BUS_ERROR;
  memcpy(buffer, cd->disc + (size_t)(fad - 150) * 2048, 2048);
  cd->hirq = SAT_CMOK | SAT_CSCT;
  return SH2_OK;
}

static sh2_stop route(sat_cd *cd, unsigned fad) {
  unsigned n = cd->first;
  for (unsigned hops = 0; hops < SAT_FILTERS; ++hops) {
    if (n >= SAT_FILTERS)
      return SH2_BAD_INPUT;
    const sat_filter *f = &cd->filters[n];
    int match = 1;
    if (f->mode) {
      // Mode 1 sectors carry no subheader. Their file, channel, submode
      // and coding fields compare as zero (not hardware-qualified).
      static const uint8_t none[4];
      const uint8_t *sub = cd->subheaders ? cd->subheaders[fad - 150] : none;
      for (unsigned j = 0; j < 4; j++)
        if ((f->mode & (1u << j)) && ((sub[j] & f->mask[j]) != f->expected[j]))
          match = 0;
      if (f->mode & 16)
        match = !match;
    }
    if (match && (!f->range || fad - f->fad < f->length)) {
      sat_partition *p = &cd->partitions[f->partition ? f->partition - 1 : n];
      return enqueue(cd, p, fad);
    }
    if (!f->next) {
      cd->hirq = SAT_CMOK;
      return SH2_OK;
    }
    n = f->next - 1;
  }
  return SH2_BAD_INPUT;
}

// Sectors each second: a data track is read at double speed, an audio track at
// single speed (Mednafen reference). Titles budget their loads by it.
unsigned sat_cd_rate(const sat_cd *cd) { return track_at(cd, cd->next_fad) ? 75 : 150; }

// One sector per transport edge. A full partition applies backpressure
// without advancing FAD. No streaming command establishes executable state.
sh2_stop sat_cd_edge(sat_cd *cd) {
  if (!cd->sector_due || !cd->period || cd->next_fad >= cd->stop_fad)
    return SH2_BAD_INPUT;
  if (UINT64_MAX - cd->sector_due < cd->period)
    return SH2_CYCLE_OVERFLOW;
  unsigned fad = cd->next_fad, track = track_at(cd, fad);
  if (!track) {
    if (cd->put) {
      cd->sector_due += cd->period;
      return SH2_OK;
    }
    uint16_t old = cd->hirq;
    sh2_stop status = cd->file_partition ? enqueue(cd, cd->partitions + cd->file_partition - 1, fad)
                                         : route(cd, fad);
    if (status == SH2_BUS_ERROR) {
      cd->hirq |= SAT_BFUL;
      cd->sector_due += cd->period;
      return SH2_OK;
    }
    if (status != SH2_OK)
      return status;
    cd->hirq = (uint16_t)(old | (cd->hirq & SAT_CSCT));
  } else {
    unsigned start = cd->tracks[track].index1;
    static const uint8_t silence[2352] = {0};
    const uint8_t *frame = silence;
    uint8_t fetched[2352];
    if (fad >= start) {
      if ((!cd->raw && !cd->frame) || !cd->file_frames)
        return SH2_MISSING;
      unsigned offset = cd->file_frames[track];
      if (offset >= cd->raw_frames || fad - start >= cd->raw_frames - offset)
        return SH2_BAD_INPUT;
      if (cd->raw)
        frame = cd->raw + (size_t)(offset + fad - start) * 2352;
      else if (cd->frame(cd->frame_context, offset + fad - start, fetched))
        frame = fetched;
    }
    if (cd->audio)
      cd->audio(cd->audio_context, fad, frame);
  }
  cd->fad = fad;
  if (++cd->next_fad == cd->stop_fad && cd->repeat && !cd->file_partition) {
    if (cd->repeat < 15)
      --cd->repeat;
    cd->next_fad = cd->play_from;
    cd->sector_due += cd->period;
  } else if (cd->next_fad == cd->stop_fad) {
    cd->hirq |= cd->file_partition ? SAT_EFLS : SAT_PEND;
    // A play ends when the drive reaches its end address, so that is the
    // position a finished play reports, not its last sector (Mednafen
    // reference). The file library waits for it before it starts another read.
    cd->fad = cd->stop_fad;
    cd->sector_due = cd->file_partition = cd->stop_fad = cd->playing = 0;
  } else
    cd->sector_due += cd->period;
  return SH2_OK;
}

static void response(sat_cd *cd, unsigned status, unsigned b, unsigned c, unsigned d,
                     unsigned flags) {
  cd->cr[0] = (uint16_t)status;
  cd->cr[1] = (uint16_t)b;
  cd->cr[2] = (uint16_t)c;
  cd->cr[3] = (uint16_t)d;
  cd->hirq = (uint16_t)(flags | SAT_CMOK);
  cd->index = 0;
}

sh2_stop sat_cd_report(sat_cd *cd) {
  if (!cd->report_period || !cd->disc || !cd->sectors)
    return SH2_BAD_INPUT;
  if (UINT64_MAX - cd->report_due < cd->report_period)
    return SH2_CYCLE_OVERFLOW;
  cd->report_due += cd->report_period;
  cd->hirq |= SAT_SCDQ;
  if (cd->due || cd->index || cd->reply_pending || !(cd->hirq & SAT_CMOK))
    return SH2_OK;
  unsigned track = track_at(cd, cd->fad);
  unsigned start = track ? cd->tracks[track].index1 : 150;
  cd->cr[0] = cd->playing ? 0x2300 : 0x2200;
  cd->cr[1] = (uint16_t)((track ? 0x100u : 0x4100u) + track + 1);
  cd->cr[2] = (uint16_t)((cd->fad >= start ? 256u : 0u) | (cd->fad >> 16));
  cd->cr[3] = (uint16_t)cd->fad;
  return SH2_OK;
}

static void payload(sat_cd *cd, unsigned length) {
  cd->data_port.length = length;
  cd->consumed = 0;
  cd->buffered = &cd->data_port;
  response(cd, 0x4200, length / 2, 0, 0, SAT_DRDY);
}

static unsigned packed(unsigned n) { return (n / 10) * 16 + n % 10; }
static void msf(uint8_t *p, unsigned frames) {
  p[0] = (uint8_t)packed(frames / 4500);
  p[1] = (uint8_t)packed(frames / 75 % 60);
  p[2] = (uint8_t)packed(frames % 75);
}

// Directory records have dual-endian extent and size. Refuse ambiguous
// records before installing the new directory or queuing any data.
static int extent(const sat_cd *cd, const uint8_t *r, unsigned *block, unsigned *size) {
  if (r[0] < 34 || r[1] || r[32] > r[0] - 33 || r[25] & 128 || r[26] || r[27])
    return 0;
  for (unsigned i = 0; i < 4; i++)
    if (r[2 + i] != r[9 - i] || r[10 + i] != r[17 - i])
      return 0;
  *block = sat_read_be(r + 6, 4);
  *size = sat_read_be(r + 14, 4);
  // A record may describe an extent outside the supplied data track (for
  // example a file aliasing a later audio track). It stays listable; only
  // reads and directory changes require the extent inside the cooked data.
  (void)cd;
  return *block <= 0x1fffff - 150 && (*size + 2047ull) / 2048 <= 0x1fffffu - 150 - *block;
}
static int cooked(const sat_cd *cd, unsigned block, unsigned size) {
  return block < cd->sectors && size <= (cd->sectors - block) * 2048;
}
static sh2_stop filesystem(sat_cd *cd, unsigned op, unsigned last) {
  unsigned id = ((cd->cr[2] & 255u) << 16) | last;
  unsigned n = cd->cr[2] >> 8;
  if (op == 0x75) {
    cd->sector_due = cd->file_partition = cd->stop_fad = cd->playing = 0;
    response(cd, 0x200, 0, 0, 0, 512);
    return SH2_OK;
  }
  if (op == 0x70 && id == 0xffffff) {
    if (cd->sectors <= 16)
      return SH2_BAD_INPUT;
    const uint8_t *p = cd->disc + 16 * 2048;
    unsigned block, size;
    if (memcmp(p, "\1CD001\1", 7) || !extent(cd, p + 156, &block, &size) ||
        !cooked(cd, block, size) || !(p[181] & 2) || !size)
      return SH2_BAD_INPUT;
    cd->directory = block;
    cd->dir_size = size;
    response(cd, 0x200, 0, 0, 0, 512);
    return SH2_OK;
  }
  if (!cd->dir_size)
    return SH2_MISSING;
  unsigned count = 0;
  for (unsigned i = 0; i < cd->dir_size;) {
    const uint8_t *r = cd->disc + cd->directory * 2048u + i;
    if (!*r) {
      i += 2048 - i % 2048;
      continue;
    }
    unsigned block, size;
    if (*r > 2048 - i % 2048 || *r > cd->dir_size - i || !extent(cd, r, &block, &size))
      return SH2_BAD_INPUT;
    if (count == id && op != 0x72) {
      if (op == 0x73) {
        sat_write_be(cd->sector, 4, block + 150);
        sat_write_be(cd->sector + 4, 4, size);
        cd->sector[8] = r[26];
        cd->sector[9] = r[27];
        cd->sector[10] = (uint8_t)id;
        cd->sector[11] = r[25];
        payload(cd, 12);
        return SH2_OK;
      }
      if ((op == 0x70 || op == 0x74) && !cooked(cd, block, size))
        return SH2_MISSING;
      if (op == 0x70 && (r[25] & 2) && size) {
        cd->directory = block;
        cd->dir_size = size;
        response(cd, 0x200, 0, 0, 0, 512);
        return SH2_OK;
      }
      if (op == 0x74 && !(r[25] & 2) && n < SAT_FILTERS) {
        unsigned offset = ((cd->cr[0] & 255u) << 16) | cd->cr[1];
        unsigned sectors = (size + 2047) / 2048;
        if (offset >= sectors || cd->stop_fad)
          return SH2_BAD_INPUT;
        if (sectors - offset > 1 || !available(cd)) {
          cd->next_fad = 150 + block + offset;
          cd->stop_fad = 150 + block + sectors;
          cd->file_partition = n + 1;
          cd->playing = 1;
          response(cd, 0x300, 0, 0, 0, 0);
          return SH2_OK;
        }
        sat_partition *part = cd->partitions + n;
        for (unsigned j = offset; j < sectors; j++) {
          memcpy(append(cd, part), cd->disc + (block + j) * 2048u, 2048);
        }
        cd->fad = 150 + block + sectors;
        response(cd, 0x200, 0, 0, 0, 512 | SAT_CSCT);
        return SH2_OK;
      }
      return SH2_UNSUPPORTED;
    }
    i += *r;
    ++count;
  }
  if (op != 0x72 || count < 2 || count > 65537)
    return SH2_BAD_INPUT;
  response(cd, 0x200, count - 2, 256, 2, 512);
  return SH2_OK;
}
// A disc position as a command gives it: a frame address, marked by bit 23, or
// a track in bits 8 to 15 (the index below it is taken as the track's start).
static int located(const sat_cd *cd, unsigned position, unsigned end, unsigned *fad) {
  const unsigned count = cd->track_count ? cd->track_count : 1, track = position >> 8;
  if (position & 0x800000)
    *fad = position & 0x7fffff;
  else if (!track || track > count)
    return 0;
  else
    *fad = track > 1 ? cd->tracks[track - 1].index1 : 150;
  return *fad >= 150 && *fad < end;
}

static sh2_stop drive(sat_cd *cd, unsigned op, unsigned last) {
  if (op == 6) {
    unsigned words = cd->buffered ? cd->consumed / 2 : cd->words;
    cd->buffered = NULL;
    cd->consumed = cd->put = cd->words = 0;
    response(cd, cd->disc ? 0x200 : 0x700, words, 0, 0, SAT_EHST);
    return SH2_OK;
  }
  // Get Status and Get Buffer Size may ask during a sector transfer. They
  // leave the transfer and its latched flags in place and only add CMOK.
  uint16_t during = cd->buffered && (!op || op == 0x50) ? cd->hirq : 0;
  if (cd->buffered && op && op != 0x50)
    return SH2_BUS_ERROR;
  if (op == 4) {
    cd->sector_due = cd->file_partition = cd->stop_fad = cd->playing = 0;
    cd->fad = 150;
    cd->connected = 0;
    cd->disconnected = 0;
    memset(cd->partitions, 0, sizeof cd->partitions);
    memset(cd->filters, 0, sizeof cd->filters);
    // Initialize never reports a disc change, not even for the soft-reset
    // flag (CR1 bit 0): firmware issues that form just before handing over,
    // and titles exit to the system menu when DCHG is then set. It ends any
    // selector operation (ESEL), which titles wait for before their next
    // command (Yabause reference, not hardware-qualified).
    response(cd, cd->disc ? 0x200 : 0x700, 0, 0, 0, 0x40);
    return SH2_OK;
  }
  if (!cd->disc || !cd->sectors || cd->sectors > 0x1fffff)
    return SH2_MISSING;
  unsigned count = cd->track_count ? cd->track_count : 1;
  unsigned end = cd->track_count ? cd->leadout : 150 + (unsigned)cd->sectors;
  unsigned fad = cd->fad ? cd->fad : 150;
  if (op == 0x11) {
    unsigned position = ((cd->cr[0] & 255u) << 16) | cd->cr[1];
    if (position && position != 0xffffff && !located(cd, position, end, &fad))
      return SH2_BAD_INPUT;
    cd->sector_due = cd->file_partition = cd->stop_fad = cd->playing = 0;
  }
  if (op == 0xe0 || op == 0xe1) {
    // Device authentication. Authenticate checks the first user sector for the
    // system signature and latches 4 for a Saturn disc or 2 for any other data disc.
    // Is Device Authenticated reports that latch, zero before authentication.
    if (cd->cr[0] & 255 || cd->cr[1] || cd->cr[2] || last)
      return SH2_BAD_INPUT;
    if (op == 0xe0) {
      cd->auth = cd->sectors && !memcmp(cd->disc, "SEGA SEGASATURN ", 16) ? 4 : 2;
      response(cd, cd->playing ? 0x300 : 0x200, 0, 0, 0, SAT_EFLS);
    } else
      response(cd, cd->playing ? 0x300u : 0x200u, cd->auth, 0, 0, 0);
    return SH2_OK;
  }
  if (op == 3) {
    // Get Session Info. Every modeled image is one session. Session 0 reports the
    // session count and lead-out FAD, session 1 its number and its start relative
    // to the first data sector (firmware adds the 150-frame pregap itself).
    unsigned session = cd->cr[0] & 255;
    if (cd->cr[1] || cd->cr[2] || last || session > 1)
      return SH2_BAD_INPUT;
    unsigned value = session ? 0 : end;
    response(cd, cd->playing ? 0x300 : 0x200, 0, 1u << 8 | ((value >> 16) & 255), value & 65535, 0);
    return SH2_OK;
  }
  if (op == 0x60) {
    // Set Sector Length: only the 2048-byte cooked form (code 0) for both
    // the get (CR1 low byte) and put (CR2 high byte) sides. 0xff leaves a
    // side unchanged, and every side is already cooked.
    unsigned get = cd->cr[0] & 255, put = cd->cr[1] >> 8;
    if ((get && get != 255) || (put && put != 255) || (cd->cr[1] & 255) || cd->cr[2] || last)
      return SH2_UNSUPPORTED;
    response(cd, cd->playing ? 0x300 : 0x200, 0, 0, 0, SAT_ESEL);
    return SH2_OK;
  }
  if (op == 0x50) {
    // Get Buffer Size: the free blocks, 24 selectors and 200 blocks in all.
    if (cd->cr[0] & 255 || cd->cr[1] || cd->cr[2] || last)
      return SH2_BAD_INPUT;
    response(cd, cd->playing ? 0x300 : 0x200, available(cd), 0x1800, SAT_DEPTH, 0);
    if (during)
      cd->hirq = (uint16_t)(during | SAT_CMOK);
    return SH2_OK;
  }
  if (op == 0x67) {
    // Get Copy Error. Sector copy and move are not modeled, so none can have failed.
    if (cd->cr[1] || cd->cr[2] || last)
      return SH2_BAD_INPUT;
    response(cd, cd->playing ? 0x300 : 0x200, 0, 0, 0, 0);
    return SH2_OK;
  }
  unsigned track = track_at(cd, fad);
  unsigned start = track ? cd->tracks[track].index1 : 150;
  unsigned control = track ? 1 : 65;
  if (op == 0 || op == 0x11) {
    cd->fad = fad;
    response(cd, cd->playing ? 0x300 : 0x200, control * 256 + track + 1,
             (fad >= start ? 256u : 0u) | (fad >> 16), fad, op ? 0x10 : 0);
    if (during)
      cd->hirq = (uint16_t)(during | SAT_CMOK);
    return SH2_OK;
  }
  if (op == 2) {
    memset(cd->sector, 255, 408);
    sat_write_be(cd->sector, 4, 0x41000096);
    sat_write_be(cd->sector + 396, 4, 0x41010000);
    for (unsigned i = 1; i < count; i++)
      sat_write_be(cd->sector + 4 * i, 4, 0x01000000u + cd->tracks[i].index1);
    unsigned last_control = count == 1 ? 0x41000000u : 0x01000000u;
    sat_write_be(cd->sector + 400, 4, last_control + (count << 16));
    sat_write_be(cd->sector + 404, 4, last_control + end);
    payload(cd, 408);
    return SH2_OK;
  }
  if (op == 0x20 && !(cd->cr[0] & 255)) {
    cd->sector[0] = (uint8_t)control;
    cd->sector[1] = (uint8_t)packed(track + 1);
    cd->sector[2] = (uint8_t)(fad >= start);
    msf(cd->sector + 3, fad >= start ? fad - start : start - fad);
    cd->sector[6] = 0;
    msf(cd->sector + 7, fad);
    payload(cd, 10);
    return SH2_OK;
  }
  if (op >= 0x70 && op <= 0x75)
    return filesystem(cd, op, last);
  unsigned n = cd->cr[2] >> 8;
  if (n >= SAT_FILTERS || (cd->cr[2] & 255) || !last)
    return SH2_BAD_INPUT;
  sat_partition *part = cd->partitions + n;
  unsigned offset = cd->cr[1];
  if (op == 0x64) {
    if (offset || last > available(cd))
      return SH2_BAD_INPUT;
    cd->put = n + 1;
    payload(cd, 2048 * last);
    return SH2_OK;
  }
  if (offset >= part->count)
    return SH2_MISSING;
  if (last == 65535)
    last = part->count - offset;
  if (last > part->count - offset)
    return SH2_BAD_INPUT;
  if (op != 0x62) {
    for (unsigned i = 0; i < last; i++)
      memcpy(cd->sector + 2048 * i, cd->pool[part->slot[(part->front + offset + i) % SAT_DEPTH]],
             2048);
    payload(cd, 2048 * last);
  } else
    response(cd, 0x200, 0, 0, 0, SAT_EHST);
  if (op != 0x61) {
    if (!offset)
      part->front = (part->front + last) % SAT_DEPTH;
    else
      for (unsigned i = offset; i + last < part->count; i++)
        part->slot[(part->front + i) % SAT_DEPTH] =
            part->slot[(part->front + i + last) % SAT_DEPTH];
    part->count -= last;
  }
  return SH2_OK;
}

// CR4 commits the request. CMOK, CSCT,
// DRDY and EHST are latched until a guest writes zero to their bits.
static sh2_stop command(sat_cd *cd, uint16_t last) {
  unsigned op = cd->cr[0] >> 8;
  // Play Disc: CR3's high byte is the play mode, whose low four bits count
  // repeats, and its low byte bit 7 marks a sector-count end position. Tracks and
  // "where it is" (all ones) are turned into the frame and count encoding below.
  unsigned repeat = 0;
  const unsigned from = (cd->cr[0] & 255u) << 16 | cd->cr[1], to = (cd->cr[2] & 255u) << 16 | last;
  const int plain = (from & 0x800000) && (cd->cr[2] & 0x8080) && from != 0xffffff && to != 0xffffff;
  if (op == 0x10 && !plain && cd->disc && !cd->buffered) {
    const unsigned count = cd->track_count;
    const unsigned end = count ? cd->leadout : 150 + (unsigned)cd->sectors;
    unsigned start = cd->play_from, stop = end, mode = cd->cr[2] >> 8 & 127;
    const int resume = from == 0xffffff, same = to == 0xffffff;
    if ((resume || same) && !cd->play_to)
      return SH2_BAD_INPUT;
    if (!resume && !located(cd, from ? from : 0x800000 | 150, end, &start))
      return SH2_BAD_INPUT;
    if (same)
      stop = cd->play_to;
    else if (to & 0x800000)
      stop = start + (to & 0x7fffff);
    else if (to) { // through the end of that track
      if (to >> 8 < 1 || to >> 8 > (count ? count : 1))
        return SH2_BAD_INPUT;
      stop = to >> 8 < count ? cd->tracks[to >> 8].index0 : end;
    }
    if (stop <= start || stop > end)
      return SH2_BAD_INPUT;
    const unsigned next = resume && cd->fad >= start && cd->fad < stop ? cd->fad : start;
    repeat = mode == 127 ? cd->repeat : mode & 15;
    cd->cr[0] = (uint16_t)(0x1080 | next >> 16);
    cd->cr[1] = (uint16_t)next;
    cd->cr[2] = (uint16_t)(0x8000 | (stop - next) >> 16);
    last = (uint16_t)(stop - next);
    cd->play_from = start;
  } else if (op == 0x10) {
    if (cd->cr[2] & 0x80) {
      repeat = (cd->cr[2] >> 8 & 127) == 127 ? cd->repeat : cd->cr[2] >> 8 & 15;
      cd->cr[2] = (uint16_t)(0x8000 | (cd->cr[2] & 127));
    }
    cd->play_from = (cd->cr[0] & 127u) << 16 | cd->cr[1];
  }
  if (op == 0x10 && (cd->cr[0] & 128) && (cd->cr[2] & 0xff80) == 0x8000) {
    unsigned start = ((cd->cr[0] & 127u) << 16) | cd->cr[1];
    unsigned length = ((cd->cr[2] & 127u) << 16) | last;
    unsigned end = cd->track_count ? cd->leadout : 150 + (unsigned)cd->sectors;
    // Only a compiled extent is delivered at once; a connected drive takes its time
    // for one sector too, and reports the end address after it.
    if (length != 1 || cd->connected || track_at(cd, start)) {
      if (!cd->disc || cd->sectors > 0x1fffff || cd->buffered || !length || start < 150 ||
          start >= end || length > end - start)
        return SH2_BAD_INPUT;
      if (!track_at(cd, start) && !cd->connected)
        return SH2_MISSING;
      if (start + length > 150 + cd->sectors && ((!cd->raw && !cd->frame) || !cd->file_frames))
        return SH2_MISSING;
      cd->file_partition = 0;
      cd->fad = cd->next_fad = start;
      cd->stop_fad = cd->play_to = start + length;
      cd->repeat = repeat;
      cd->playing = 1;
      response(cd, 0x300, 0, 0, 0, 0);
      return SH2_OK;
    }
    if (cd->stop_fad)
      return SH2_BUS_ERROR;
  }
  if (op == 0x63 && !cd->buffered && cd->disc)
    return drive(cd, op, last);
  if ((!op && cd->disc) || op == 2 || op == 3 || op == 0xe0 || op == 0xe1 || op == 4 || op == 6 ||
      op == 0x11 || op == 0x20 || op == 0x61 || op == 0x62 || op == 0x64 || op == 0x50 ||
      op == 0x60 || op == 0x67 || (op >= 0x70 && op <= 0x75))
    return drive(cd, op, last);
  if (op == 0x30 || op == 0x40 || op == 0x42 || op == 0x44 || op == 0x46 || op == 0x48 ||
      op == 0x51 || op == 0x52 || op == 0x53)
    return selector(cd, last);
  if (op == 1 && !cd->buffered) {
    // Synthetic controller revision 1 without an MPEG expansion.
    cd->cr[0] = cd->disc ? 0x0200 : 0x0700;
    cd->cr[1] = 1;
    cd->cr[2] = 0;
    last = 0x0400;
    cd->hirq |= SAT_CMOK;
  } else if (!cd->disc && !cd->cr[0] && !cd->cr[1] && !cd->cr[2] && !last && !cd->buffered) {
    cd->cr[0] = 0x07ff;
    cd->cr[1] = 0xffff;
    cd->cr[2] = 0xffff;
    last = 0xffff;
    cd->hirq |= SAT_CMOK;
  } else if ((cd->cr[0] & 0xff00) == 0x1000 && cd->cr[2] == 0x8000 && last == 1) {
    uint32_t fad = ((cd->cr[0] & 127u) << 16) | cd->cr[1];
    if (!(cd->cr[0] & 128) || fad < 150 || fad - 150 >= cd->sectors || cd->buffered)
      return SH2_BUS_ERROR;
    if (cd->disconnected || !cd->disc || cd->sectors > SIZE_MAX / 2048u)
      return SH2_MISSING;
    const sat_module *found = NULL;
    for (unsigned i = 0; i < cd->count; ++i) {
      const sat_module *p = &cd->modules[i];
      if (p->block != fad - 150)
        continue;
      if (found || !p->image || !p->length || !p->bytes || p->length > 2048 ||
          (p->length | p->address) % 4 || p->address - SAT_HIGH > SAT_SIZE - p->length)
        return SH2_BAD_INPUT;
      found = p;
    }
    if (!found)
      return SH2_MISSING;
    const uint8_t *src = cd->disc + (size_t)found->block * 2048;
    if (memcmp(src, found->bytes, found->length))
      return SH2_CHANGED;
    memcpy(cd->sector, src, 2048);
    cd->consumed = 0;
    cd->buffered = found;
    cd->hirq = SAT_CMOK | SAT_CSCT;
    cd->cr[0] = 0x0300;
  } else if (cd->cr[0] == 0x6300 && !cd->cr[1] && !cd->cr[2] && last == 1 && cd->buffered &&
             !cd->consumed) {
    cd->hirq = SAT_CMOK | SAT_DRDY;
    cd->cr[0] = 0x4300;
  } else
    return SH2_UNSUPPORTED;
  cd->index = 0;
  cd->cr[3] = last;
  return SH2_OK;
}

sh2_stop sat_cd_bus(sat_cd *cd, uint32_t a, unsigned width, int write, uint32_t *v) {
  if (a == SAT_CD_PIO) {
    if (width != 2)
      return SH2_BUS_ERROR;
    a = SAT_CD_DATA;
  }
  if (a == SAT_CD_DATA) {
    const sat_module *p = cd->buffered;
    if (!!write != !!cd->put || (width != 2 && width != 4) ||
        // The ready flag is a status bit the guest may acknowledge early. The
        // buffered payload alone gates the transfer.
        !p || p->length > sizeof cd->sector || cd->consumed > p->length ||
        p->length - cd->consumed < width)
      return SH2_BUS_ERROR;
    if (write)
      sat_write_be(cd->sector + cd->consumed, width, *v);
    else
      *v = sat_read_be(cd->sector + cd->consumed, width);
    cd->consumed += width;
    if (cd->consumed == p->length) {
      cd->words = cd->consumed / 2;
      if (cd->put) {
        sat_partition *part = cd->partitions + cd->put - 1;
        for (unsigned i = 0; i < p->length; i += 2048) {
          uint8_t *buffer = append(cd, part);
          if (!buffer) // the put was admitted against the free count; a stream may have taken it
                       // since
            return SH2_BUS_ERROR;
          memcpy(buffer, cd->sector + i, 2048);
        }
        cd->put = 0;
      }
      // The port delivers bytes, never executable authority.
      cd->buffered = NULL;
      cd->consumed = 0;
      cd->hirq = (uint16_t)((cd->hirq & ~SAT_DRDY) | SAT_EHST);
    }
    return SH2_OK;
  }
  if (width != 2 || (a & 3))
    return SH2_BUS_ERROR;
  if (a == SAT_HMASK) {
    if (write)
      cd->mask = (uint16_t)*v;
    else
      *v = cd->mask;
    return SH2_OK;
  }
  if (a == SAT_HIRQ) {
    if (write)
      cd->hirq &= (uint16_t)*v;
    else
      *v = cd->hirq;
    return SH2_OK;
  }
  unsigned n = (a - SAT_CR1) / 4;
  if (n >= 4)
    return SH2_BUS_ERROR;
  if (cd->due)
    return SH2_BUS_ERROR;
  if (!write) {
    *v = cd->cr[n];
    if (n == 3)
      cd->reply_pending = 0;
  } else if (n != cd->index || (cd->hirq & SAT_CMOK))
    return SH2_BUS_ERROR;
  else if (n == 3) {
    uint16_t pending = cd->hirq;
    sh2_stop result = command(cd, (uint16_t)*v);
    if (result == SH2_OK && cd->report_period)
      cd->reply_pending = 1;
    cd->hirq |= pending;
    return result;
  } else {
    cd->cr[n] = (uint16_t)*v;
    ++cd->index;
  }
  return SH2_OK;
}

sh2_stop sat_cd_transfer(sat_machine *m) {
  sat_cd *cd = m->cd;
  if (!cd || !cd->buffered || (cd->hirq & (SAT_DRDY | SAT_CMOK)) != SAT_DRDY)
    return SH2_BAD_INPUT;
  return sat_dma_start(m, SAT_CD_DATA, cd->buffered->address, cd->buffered->length);
}

int sat_visible(const sat_chip *c, const sat_module *p) {
  if (!p || c->unknown_visibility || (c->line_valid && p->address < SAT_HIGH + 16))
    return 0;
  if (!p->length || !p->bytes || p->length > SAT_SIZE ||
      p->address - SAT_HIGH > SAT_SIZE - p->length ||
      memcmp(c->board->high + (p->address - SAT_HIGH), p->bytes, p->length))
    return 0;
  // Check all overlapping lines before selecting a replacement. A stale
  // second line must refuse activation even if the entry word matches.
  if (c->io.cache.ccr & 1) {
    for (unsigned off = 0; off < p->length;) {
      uint32_t a = p->address + off;
      unsigned n = 16 - (a & 15);
      if (n > p->length - off)
        n = p->length - off;
      const uint8_t *hit = sat_peek(c, a);
      if (hit && memcmp(hit, p->bytes + off, n))
        return 0;
      off += n;
    }
  }
  return 1;
}

sh2_stop sat_activate(sat_chip *c) {
  sat_cd *cd = c->board->cd;
  const sat_module *p = cd ? cd->complete : NULL;
  if (!p || !p->image || c->held || c->cpu.pending || c->request.occupancy || !sat_visible(c, p))
    return SH2_CHANGED;
  cd->active[c->id] = p;
  c->cpu.image = p->image;
  c->cpu.pc = p->address;
  c->cpu.sleeping = 0;
  return SH2_OK;
}
