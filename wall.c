/*
 * A crappy utility to set the X root-window wallpaper using stb_image.
 * Configuration is stored in "$HOME/.wp.json".
 * Supported display modes: center, fill, max, scale, tile.
 * A solid background colour can be given in 3- or 6-digit hex notation.
 *
 * Usage:
 *   wall <image> [-m mode] [-x N] [-y N] [-c RRGGBB]
 *   wall // restore saved settings
 *
 * Copyright (C) 2026 Kit Sylvester <nekotwo@disroot.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xinerama.h>
#include <argp.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

// NOLINTBEGIN
#define SJ_IMPL
#include "lib/sj.h"
#define STB_IMAGE_IMPLEMENTATION
#include "lib/stb_image.h"
#define STBIR_DEFAULT_FILTER_DOWNSAMPLE STBIR_FILTER_CATMULLROM
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "lib/stb_image_resize2.h"
// NOLINTEND

#define CONFIG_FILE "%s/.wp.json"

static inline void strcopy(char *dest, size_t dest_size, const char *src,
                           size_t src_len) {
  if (src_len < dest_size) {
    memcpy(dest, src, src_len);
    dest[src_len] = 0;
  } else if (dest_size != 0) {
    dest[0] = 0;
  }
}

static char doc[] = "Set X root-window wallpaper using stb_image.\v"
                    "Run without arguments to restore saved settings.";

static char args_doc[] = "[IMAGE]";

// Wallpaper display modes.
typedef enum {
  WM_CENTER,
  WM_FILL,
  WM_MAX,
  WM_SCALE,
  WM_TILE,
  WM_COUNT
} wallpaper_mode;

// Lookup table for mode names.
static const struct {
  const char *name;
  wallpaper_mode mode;
} mode_lut[] = {
    {"center", WM_CENTER}, {"fill", WM_FILL}, {"max", WM_MAX},
    {"scale", WM_SCALE},   {"tile", WM_TILE},
};

// Serializable user configuration.
typedef struct {
  char path[PATH_MAX];
  wallpaper_mode mode;
  int offset_x;
  int offset_y;
  char bg_color[8];
} wallpaper_config;

// Arguments passed through argp.
typedef struct {
  char *image;
  char *mode_str;
  char *color;
  int offset_x;
  int offset_y;
  int has_offset_x;
  int has_offset_y;
  int has_mode;
} arguments;

// Utility helpers
static void die(const char *message) __attribute__((noreturn));
static void die(const char *message) {
  perror(message);
  exit(EXIT_FAILURE);
}

// Convert textual mode name to enum. Terminates on failure.
static wallpaper_mode parse_mode(const char *str) {
  for (size_t idx = 0; idx < sizeof mode_lut / sizeof *mode_lut; ++idx) {
    if (strcmp(str, mode_lut[idx].name) == 0) {
      return mode_lut[idx].mode;
    }
  }

  (void)fprintf(stderr,
                "Invalid mode: %s\nAllowed: center fill max scale tile\n", str);
  exit(EXIT_FAILURE);
}

// Hex digit to integer (0-15).
static inline int hex_val(int chr) {
  return (chr <= '9') ? chr - '0' : 10 + (chr & 0x5F) - 'A';
}

static char *get_config_path(char *buffer, size_t size) {
  const char *home = getenv("HOME");
  if (!home) {
    die("HOME not set");
  }
  (void)snprintf(buffer, size, CONFIG_FILE, home);
  return buffer;
}

// JSON helpers
static int js_eq(sj_Value val, const char *str) {
  size_t length = strlen(str);
  return val.type == SJ_STRING && (size_t)(val.end - val.start) == length &&
         strncmp(val.start, str, length) == 0;
}

static void js_str(char *dest, size_t size, sj_Value val) {
  if (val.type == SJ_STRING) {
    strcopy(dest, size, val.start, (size_t)(val.end - val.start));
  }
}

static int js_int(sj_Value val) {
  return val.type == SJ_NUMBER ? (int)strtol(val.start, NULL, 10) : 0;
}

// Persistent configuration I/O
static void save_config(const wallpaper_config *cfg) {
  char path[PATH_MAX];
  FILE *file = fopen(get_config_path(path, sizeof path), "w");
  if (!file) {
    die("open config");
  }

  (void)fprintf(file, "{\n");
  (void)fprintf(file, "  \"path\": \"%s\",\n", cfg->path);
  (void)fprintf(file, "  \"mode\": \"%s\"", mode_lut[cfg->mode].name);

  if ((cfg->mode == WM_FILL || cfg->mode == WM_CENTER || cfg->mode == WM_MAX) &&
      (cfg->offset_x || cfg->offset_y)) {
    (void)fprintf(file, ",\n  \"offset\": [%d, %d]", cfg->offset_x,
                  cfg->offset_y);
  }

  if (cfg->bg_color[0] != '\0') {
    (void)fprintf(file, ",\n  \"background_color\": \"%s\"", cfg->bg_color);
  }
  (void)fprintf(file, "\n}\n");
  (void)fclose(file);
}

static int load_config(wallpaper_config *cfg) {
  char path[PATH_MAX];
  FILE *file = fopen(get_config_path(path, sizeof path), "r");
  if (!file) {
    return 0;
  }

  char buf[8192];
  size_t bytes_read = fread(buf, 1, sizeof(buf) - 1, file);
  buf[bytes_read] = '\0';
  (void)fclose(file);

  // Initialize defaults
  cfg->path[0] = '\0';
  int has_mode = 0;
  cfg->offset_x = cfg->offset_y = 0;
  cfg->bg_color[0] = '\0';

  sj_Reader reader = sj_reader(buf, bytes_read);
  sj_Value root = sj_read(&reader);

  if (reader.error || root.type != SJ_OBJECT) {
    (void)fprintf(stderr, "JSON parse error: %s\n",
                  reader.error ? reader.error : "root is not an object");
    return 0;
  }

  sj_Value key;
  sj_Value val;

  while (sj_iter_object(&reader, root, &key, &val)) {
    if (js_eq(key, "path")) {
      js_str(cfg->path, sizeof(cfg->path), val);
    } else if (js_eq(key, "mode")) {
      char mode_str[32];
      js_str(mode_str, sizeof(mode_str), val);
      cfg->mode = parse_mode(mode_str);
      has_mode = 1;
    } else if (js_eq(key, "offset") && val.type == SJ_ARRAY) {
      sj_Value arr_val;
      int idx = 0;
      while (sj_iter_array(&reader, val, &arr_val)) {
        if (idx == 0) {
          cfg->offset_x = js_int(arr_val);
        } else if (idx == 1) {
          cfg->offset_y = js_int(arr_val);
        }
        idx++;
      }
    } else if (js_eq(key, "background_color")) {
      js_str(cfg->bg_color, sizeof(cfg->bg_color), val);
    }
  }

  if (cfg->path[0] == '\0' || !has_mode) {
    (void)fprintf(stderr, "Config missing path or mode\n");
    return 0;
  }

  return 1;
}

// X11 helpers

// Create a 24-bit pixmap and paint it with a RGB colour string.
static Pixmap get_or_create_root_pixmap(Display *dpy, Window root, int width,
                                        int height, const char *hex,
                                        int *created) {
  Atom atom_root_pixmap = XInternAtom(dpy, "_XROOTPMAP_ID", False);
  Pixmap pix = None;
  Pixmap old_pix = None;
  Atom actual_type;
  int actual_format;
  unsigned long n_items;
  unsigned long bytes_after;
  unsigned char *data = NULL;
  *created = 0;

  if (XGetWindowProperty(dpy, root, atom_root_pixmap, 0, 1, False, XA_PIXMAP,
                         &actual_type, &actual_format, &n_items, &bytes_after,
                         &data) == Success &&
      actual_type == XA_PIXMAP && actual_format == 32 && n_items == 1) {
    old_pix = *(Pixmap *)data;
    pix = old_pix;
  }
  if (data) {
    XFree(data);
  }

  if (pix != None) {
    Window root_ret;
    int x_pos;
    int y_pos;
    unsigned int width_ret;
    unsigned int height_ret;
    unsigned int border_ret;
    unsigned int depth_ret;
    if (!XGetGeometry(dpy, pix, &root_ret, &x_pos, &y_pos, &width_ret,
                      &height_ret, &border_ret, &depth_ret) ||
        width_ret != (unsigned int)width ||
        height_ret != (unsigned int)height) {
      pix = None;
    }
  }

  if (pix == None) {
    if (old_pix != None) {
      XKillClient(dpy, old_pix);
    }
    pix = XCreatePixmap(dpy, root, (unsigned int)width, (unsigned int)height,
                        (unsigned int)DefaultDepth(dpy, DefaultScreen(dpy)));
    *created = 1;
  }

  // Always repaint the background colour
  int red = 0;
  int grn = 0;
  int blu = 0;
  size_t length = strlen(hex);
  if (length == 3) {
    red = hex_val(hex[0]) * 17;
    grn = hex_val(hex[1]) * 17;
    blu = hex_val(hex[2]) * 17;
  } else if (length == 6) {
    red = (hex_val(hex[0]) << 4) | hex_val(hex[1]);
    grn = (hex_val(hex[2]) << 4) | hex_val(hex[3]);
    blu = (hex_val(hex[4]) << 4) | hex_val(hex[5]);
  } else {
    (void)fprintf(stderr, "Invalid colour: %s\n", hex);
    exit(EXIT_FAILURE);
  }

  GC gctx = XCreateGC(dpy, pix, 0, NULL);
  XColor col = {.red = (unsigned short)(red * 257),
                .green = (unsigned short)(grn * 257),
                .blue = (unsigned short)(blu * 257),
                .flags = DoRed | DoGreen | DoBlue};

  XAllocColor(dpy, DefaultColormap(dpy, DefaultScreen(dpy)), &col);
  XSetForeground(dpy, gctx, col.pixel);
  XFillRectangle(dpy, pix, gctx, 0, 0, (unsigned int)width,
                 (unsigned int)height);
  XFreeGC(dpy, gctx);

  return pix;
}

// Parse a 3- or 6-digit hex colour string into R/G/B bytes.
static void hex_to_rgb(const char *hex, int *red, int *green, int *blue) {
  size_t length = strlen(hex);
  if (length == 3) {
    *red = hex_val(hex[0]) * 17;
    *green = hex_val(hex[1]) * 17;
    *blue = hex_val(hex[2]) * 17;
  } else if (length == 6) {
    *red = (hex_val(hex[0]) << 4) | hex_val(hex[1]);
    *green = (hex_val(hex[2]) << 4) | hex_val(hex[3]);
    *blue = (hex_val(hex[4]) << 4) | hex_val(hex[5]);
  } else {
    (void)fprintf(stderr, "Invalid colour: %s\n", hex);
    exit(EXIT_FAILURE);
  }
}

// Resize image to target dimensions and render onto pixmap, blending alpha.
static void render_image(Display *dpy, Pixmap pix,
                         const unsigned char *img_data, int img_w, int img_h,
                         int dst_x, int dst_y, int new_w, int new_h,
                         const char *hex) {
  if (new_w <= 0 || new_h <= 0) {
    return;
  }

  int bg_r;
  int bg_g;
  int bg_b;

  hex_to_rgb(hex, &bg_r, &bg_g, &bg_b);

  int screen = DefaultScreen(dpy);

  unsigned char *resized = (unsigned char *)img_data;
  if (img_w != new_w || img_h != new_h) {
    resized = malloc((size_t)new_w * (size_t)new_h * 4);
    if (!resized) {
      die("malloc");
    }
    if (!stbir_resize_uint8_linear(img_data, img_w, img_h, 0, resized, new_w,
                                   new_h, 0, STBIR_RGBA)) {
      die("stb_image_resize");
    }
  }

  Visual *vis = DefaultVisual(dpy, screen);
  int depth = DefaultDepth(dpy, screen);
  XImage *ximg = XCreateImage(dpy, vis, (unsigned int)depth, ZPixmap, 0, NULL,
                              (unsigned int)new_w, (unsigned int)new_h, 32, 0);
  if (!ximg) {
    die("XCreateImage");
  }
  ximg->data = malloc((size_t)ximg->bytes_per_line * (size_t)new_h);
  if (!ximg->data) {
    die("malloc");
  }

  for (int y_idx = 0; y_idx < new_h; ++y_idx) {
    for (int x_idx = 0; x_idx < new_w; ++x_idx) {
      int idx = (y_idx * new_w + x_idx) * 4;
      int value_r = resized[idx];
      int value_g = resized[idx + 1];
      int value_b = resized[idx + 2];
      int value_a = resized[idx + 3];

      if (value_a != 255) {
        value_r = (value_r * value_a + bg_r * (255 - value_a)) / 255;
        value_g = (value_g * value_a + bg_g * (255 - value_a)) / 255;
        value_b = (value_b * value_a + bg_b * (255 - value_a)) / 255;
      }

      unsigned long pixel =
          (((unsigned long)value_r * vis->red_mask / 255) & vis->red_mask) |
          (((unsigned long)value_g * vis->green_mask / 255) & vis->green_mask) |
          (((unsigned long)value_b * vis->blue_mask / 255) & vis->blue_mask);

      XPutPixel(ximg, x_idx, y_idx, pixel);
    }
  }

  GC gctx = XCreateGC(dpy, pix, 0, NULL);
  XPutImage(dpy, pix, gctx, ximg, 0, 0, dst_x, dst_y, (unsigned int)new_w,
            (unsigned int)new_h);
  XFreeGC(dpy, gctx);

  XDestroyImage(ximg);
  if (resized != img_data) {
    free(resized);
  }
}

// Core wallpaper routine
// NOLINTNEXTLINE(readability-function-size)
static void set_wallpaper(const wallpaper_config *cfg) {
  Display *dpy = XOpenDisplay(NULL);
  if (!dpy) {
    die("XOpenDisplay");
  }

  const int screen = DefaultScreen(dpy);
  const Window root = RootWindow(dpy, screen);
  const int root_w = DisplayWidth(dpy, screen);
  const int root_h = DisplayHeight(dpy, screen);

  int img_w = 0;
  int img_h = 0;
  int channels = 0;
  unsigned char *img_data = stbi_load(cfg->path, &img_w, &img_h, &channels, 4);
  if (!img_data) {
    (void)fprintf(stderr, "Cannot load: %s\n", cfg->path);
    XCloseDisplay(dpy);
    exit(EXIT_FAILURE);
  }

  const char *active_bg = cfg->bg_color[0] != '\0' ? cfg->bg_color : "000000";

  int created = 0;
  Pixmap pix =
      get_or_create_root_pixmap(dpy, root, root_w, root_h, active_bg, &created);

  int num_screens = 0;
  XineramaScreenInfo *screens = NULL;

  if (XineramaIsActive(dpy)) {
    screens = XineramaQueryScreens(dpy, &num_screens);
  }

  XineramaScreenInfo dummy_screen;
  if (!screens) {
    dummy_screen.x_org = 0;
    dummy_screen.y_org = 0;
    dummy_screen.width = (short)root_w;
    dummy_screen.height = (short)root_h;
    screens = &dummy_screen;
    num_screens = 1;
  }

  for (int i = 0; i < num_screens; ++i) {
    int screen_w = screens[i].width;
    int screen_h = screens[i].height;
    int x_off = screens[i].x_org;
    int y_off = screens[i].y_org;

    int dst_x = 0;
    int dst_y = 0;
    int new_w;
    int new_h;
    double scale = 1.0;
    double scale_x = 1.0;
    double scale_y = 1.0;

    switch (cfg->mode) {
    case WM_CENTER:
      dst_x = ((screen_w - img_w) / 2) + cfg->offset_x;
      dst_y = ((screen_h - img_h) / 2) + cfg->offset_y;
      render_image(dpy, pix, img_data, img_w, img_h, x_off + dst_x,
                   y_off + dst_y, img_w, img_h, active_bg);
      break;

    case WM_FILL:
      scale_x = (double)screen_w / img_w;
      scale_y = (double)screen_h / img_h;
      scale = (scale_x > scale_y) ? scale_x : scale_y;
      new_w = (int)(img_w * scale);
      new_h = (int)(img_h * scale);
      dst_x = ((screen_w - new_w) / 2) + cfg->offset_x;
      dst_y = ((screen_h - new_h) / 2) + cfg->offset_y;
      render_image(dpy, pix, img_data, img_w, img_h, x_off + dst_x,
                   y_off + dst_y, new_w, new_h, active_bg);
      break;

    case WM_MAX:
      scale_x = (double)screen_w / img_w;
      scale_y = (double)screen_h / img_h;
      scale = (scale_x < scale_y) ? scale_x : scale_y;
      new_w = (int)(img_w * scale);
      new_h = (int)(img_h * scale);
      dst_x = ((screen_w - new_w) / 2) + cfg->offset_x;
      dst_y = ((screen_h - new_h) / 2) + cfg->offset_y;
      render_image(dpy, pix, img_data, img_w, img_h, x_off + dst_x,
                   y_off + dst_y, new_w, new_h, active_bg);
      break;

    case WM_SCALE:
      render_image(dpy, pix, img_data, img_w, img_h, x_off, y_off, screen_w,
                   screen_h, active_bg);
      break;

    case WM_TILE: {
      Pixmap tile =
          XCreatePixmap(dpy, pix, (unsigned int)img_w, (unsigned int)img_h,
                        (unsigned int)DefaultDepth(dpy, screen));

      GC init_gc = XCreateGC(dpy, pix, 0, NULL);
      XCopyArea(dpy, pix, tile, init_gc, 0, 0, (unsigned int)img_w,
                (unsigned int)img_h, 0, 0);
      XFreeGC(dpy, init_gc);

      render_image(dpy, tile, img_data, img_w, img_h, 0, 0, img_w, img_h,
                   active_bg);

      GC gctx = XCreateGC(dpy, pix, 0, NULL);
      XSetTile(dpy, gctx, tile);
      XSetFillStyle(dpy, gctx, FillTiled);
      XSetTSOrigin(dpy, gctx, x_off, y_off);

      XFillRectangle(dpy, pix, gctx, x_off, y_off, (unsigned int)screen_w,
                     (unsigned int)screen_h);

      XFreeGC(dpy, gctx);
      XFreePixmap(dpy, tile);
      break;
    }

    default:
      (void)fprintf(stderr, "unhandled mode\n");
      abort();
    }
  }

  if (screens != &dummy_screen) {
    XFree(screens);
  }

  static Atom atom_root = None;
  static Atom atom_setroot = None;

  if (atom_root == None) {
    atom_root = XInternAtom(dpy, "_XROOTPMAP_ID", False);
    atom_setroot = XInternAtom(dpy, "_XSETROOT_ID", False);
  }

  XChangeProperty(dpy, root, atom_root, XA_PIXMAP, 32, PropModeReplace,
                  (unsigned char *)&pix, 1);
  XChangeProperty(dpy, root, atom_setroot, XA_PIXMAP, 32, PropModeReplace,
                  (unsigned char *)&pix, 1);

  XSetWindowBackgroundPixmap(dpy, root, pix);
  XClearWindow(dpy, root);
  XFlush(dpy);

  if (created) {
    XSetCloseDownMode(dpy, RetainPermanent);
  }

  stbi_image_free(img_data);

  XCloseDisplay(dpy);
}

// argp option definitions
static struct argp_option options[] = {
    {"mode", 'm', "MODE", 0, "Display mode (center/fill/max/scale/tile)", 0},
    {"color", 'c', "HEX", 0, "Background colour (hex notation)", 0},
    {"offset-x", 'x', "N", 0, "Horizontal offset (fill/center/max only)", 0},
    {"offset-y", 'y', "N", 0, "Vertical offset (fill/center/max only)", 0},
    {0}};

static error_t parse_opt(int key, char *arg, struct argp_state *state) {
  arguments *args = state->input;
  char *end;

  switch (key) {
  case 'm':
    args->mode_str = arg;
    args->has_mode = 1;
    break;

  case 'c': {
    size_t length = strlen(arg);
    if (!(length == 3 || length == 6) ||
        strspn(arg, "0123456789aAbBcCdDeEfF") != length) {
      argp_error(state, "Colour must be RGB or RRGGBB");
    }
    args->color = arg;
    break;
  }

  case 'x':
    args->offset_x = (int)strtol(arg, &end, 10);
    if (*end != '\0') {
      argp_error(state, "Invalid X offset: %s", arg);
    }
    args->has_offset_x = 1;
    break;

  case 'y':
    args->offset_y = (int)strtol(arg, &end, 10);
    if (*end != '\0') {
      argp_error(state, "Invalid Y offset: %s", arg);
    }
    args->has_offset_y = 1;
    break;

  case ARGP_KEY_ARG:
    if (args->image) {
      argp_error(state, "Too many arguments");
    }
    args->image = arg;
    break;

  default:
    return ARGP_ERR_UNKNOWN;
  }

  return 0;
}

static struct argp argp_parser = {options, parse_opt, args_doc, doc,
                                  NULL,    NULL,      NULL};

// Main entry point
int main(int argc, char *argv[]) {
  wallpaper_config cfg = {.mode = WM_FILL};
  cfg.bg_color[0] = '\0';

  arguments args = {0};

  argp_parse(&argp_parser, argc, argv, 0, NULL, &args);

  if (args.color) {
    strcopy(cfg.bg_color, sizeof(cfg.bg_color), args.color, strlen(args.color));
  }

  if (args.image) {
    if (!realpath(args.image, cfg.path)) {
      die("realpath");
    }

    cfg.mode = args.has_mode ? parse_mode(args.mode_str) : WM_FILL;

    if (args.has_offset_x || args.has_offset_y) {
      if (cfg.mode != WM_FILL && cfg.mode != WM_CENTER && cfg.mode != WM_MAX) {
        (void)fprintf(stderr, "Offset only valid for fill/center/max modes\n");
        return EXIT_FAILURE;
      }
      cfg.offset_x = args.offset_x;
      cfg.offset_y = args.offset_y;
    }
  } else if (!load_config(&cfg)) {
    (void)fprintf(stderr, "No stored configuration\n");
    argp_help(&argp_parser, stderr, ARGP_HELP_STD_USAGE, argv[0]);
    return EXIT_FAILURE;
  }

  set_wallpaper(&cfg);
  save_config(&cfg);
  return EXIT_SUCCESS;
}
