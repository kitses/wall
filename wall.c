/*
 * A crappy utility to set the X root-window wallpaper using stb_image.
 * Configuration is stored in "$HOME/.wp.toml".
 * Supported display modes: center, fill, max, scale, tile.
 * A solid background colour can be given in 3- or 6-digit hex notation.
 * This does not have support for multiple monitors, and will never.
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
#include <argp.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#include "strcopy.h"
#include "toml-c.h"

// NOLINTBEGIN
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"
#define STB_IMAGE_RESIZE_IMPLEMENTATION
#include "stb_image_resize2.h"
// NOLINTEND

#define CONFIG_FILE "%s/.wp.toml"

static char doc[] = "Set X root-window wallpaper using stb_image.\v"
                    "Run without arguments to restore saved settings.";

static char args_doc[] = "[IMAGE]";

// Wallpaper display modes.
typedef enum
{
    WM_Center,
    WM_Fill,
    WM_Max,
    WM_Scale,
    WM_Tile,
    WM_Count
} WallpaperMode;

// Lookup table for mode names.
static const struct
{
    const char *Name;
    WallpaperMode Mode;
} ModeLUT[] = {
    {"center", WM_Center}, {"fill", WM_Fill}, {"max", WM_Max}, {"scale", WM_Scale}, {"tile", WM_Tile},
};

// Serializable user configuration.
typedef struct
{
    char Path[PATH_MAX];
    WallpaperMode Mode;
    int OffsetX;
    int OffsetY;
    char BgColor[8];
} WallpaperConfig;

// Arguments passed through argp.
typedef struct
{
    char *Image;
    char *ModeStr;
    char *Color;
    int OffsetX;
    int OffsetY;
    int HasOffsetX;
    int HasOffsetY;
    int HasMode;
} Arguments;

// Utility helpers
static void die(const char *Message) __attribute__((noreturn));
static void die(const char *Message)
{
    perror(Message);
    exit(EXIT_FAILURE);
}

// Convert textual mode name to enum. Terminates on failure.
static WallpaperMode parseMode(const char *Str)
{
    for (size_t idx = 0; idx < sizeof ModeLUT / sizeof *ModeLUT; ++idx)
    {
        if (strcmp(Str, ModeLUT[idx].Name) == 0)
        {
            return ModeLUT[idx].Mode;
        }
    }

    (void)fprintf(stderr, "Invalid mode: %s\nAllowed: center fill max scale tile\n", Str);
    exit(EXIT_FAILURE);
}

// Hex digit to integer (0-15).
static inline int hexVal(int chr)
{
    return (chr <= '9') ? chr - '0' : 10 + (chr & 0x5F) - 'A';
}

static char *getConfigPath(char *Buffer, size_t Size)
{
    const char *Home = getenv("HOME");
    if (!Home)
    {
        die("HOME not set");
    }
    (void)snprintf(Buffer, Size, CONFIG_FILE, Home);
    return Buffer;
}

// Persistent configuration I/O
static void saveConfig(const WallpaperConfig *Cfg)
{
    char Path[PATH_MAX];
    FILE *File = fopen(getConfigPath(Path, sizeof Path), "w");
    if (!File)
    {
        die("open config");
    }

    (void)fprintf(File, "path = \"%s\"\n", Cfg->Path);
    (void)fprintf(File, "mode = \"%s\"\n", ModeLUT[Cfg->Mode].Name);

    if ((Cfg->Mode == WM_Fill || Cfg->Mode == WM_Center) && (Cfg->OffsetX || Cfg->OffsetY))
    {
        (void)fprintf(File, "offset = [%d, %d]\n", Cfg->OffsetX, Cfg->OffsetY);
    }

    (void)fprintf(File, "background_color = \"%s\"\n", Cfg->BgColor);
    (void)fclose(File);
}

static int loadConfig(WallpaperConfig *Cfg)
{
    char Path[PATH_MAX];
    char errbuf[256];

    FILE *File = fopen(getConfigPath(Path, sizeof Path), "r");
    if (!File)
    {
        return 0;
    }

    toml_table_t *root = toml_parse_file(File, errbuf, sizeof(errbuf));
    (void)fclose(File);

    if (!root)
    {
        (void)fprintf(stderr, "TOML parse error: %s\n", errbuf);
        return 0;
    }

    // Initialize defaults
    Cfg->OffsetX = Cfg->OffsetY = 0;
    strCopy(Cfg->BgColor, sizeof(Cfg->BgColor), "000000", strlen("000000"));

    // Get path
    toml_value_t path_val = toml_table_string(root, "path");
    if (!path_val.ok)
    {
        (void)fprintf(stderr, "Config missing 'path' key\n");
        toml_free(root);
        return 0;
    }
    strCopy(Cfg->Path, sizeof(Cfg->Path), path_val.u.s, strlen(path_val.u.s));
    free(path_val.u.s);

    // Get mode
    toml_value_t mode_val = toml_table_string(root, "mode");
    if (!mode_val.ok)
    {
        (void)fprintf(stderr, "Config missing 'mode' key\n");
        toml_free(root);
        return 0;
    }
    Cfg->Mode = parseMode(mode_val.u.s);
    free(mode_val.u.s);

    // Get offset array (optional)
    toml_array_t *offset_arr = toml_table_array(root, "offset");
    if (offset_arr && toml_array_len(offset_arr) >= 2)
    {
        toml_value_t x_val = toml_array_int(offset_arr, 0);
        toml_value_t y_val = toml_array_int(offset_arr, 1);
        if (x_val.ok)
        {
            Cfg->OffsetX = (int)x_val.u.i;
        }
        if (y_val.ok)
        {
            Cfg->OffsetY = (int)y_val.u.i;
        }
    }

    // Get background_color (optional)
    toml_value_t color_val = toml_table_string(root, "background_color");
    if (color_val.ok)
    {
        strCopy(Cfg->BgColor, sizeof(Cfg->BgColor), color_val.u.s, strlen(color_val.u.s));
        free(color_val.u.s);
    }

    toml_free(root);
    return 1;
}

// X11 helpers

// Create a 24-bit pixmap and paint it with a RGB colour string.
static Pixmap getOrCreateRootPixmap(Display *Dpy, Window Root, int Width, int Height, const char *Hex, int *created)
{
    Atom AtomRootPixmap = XInternAtom(Dpy, "_XROOTPMAP_ID", False);
    Pixmap Pix = None;
    Pixmap OldPix = None;
    Atom ActualType;
    int ActualFormat;
    unsigned long NItems;
    unsigned long BytesAfter;
    unsigned char *Data = NULL;
    *created = 0;

    if (XGetWindowProperty(Dpy, Root, AtomRootPixmap, 0, 1, False, XA_PIXMAP, &ActualType, &ActualFormat, &NItems,
                           &BytesAfter, &Data) == Success &&
        ActualType == XA_PIXMAP && ActualFormat == 32 && NItems == 1)
    {
        OldPix = *(Pixmap *)Data;
        Pix = OldPix;
    }
    if (Data)
    {
        XFree(Data);
    }

    if (Pix != None)
    {
        Window RootRet;
        int xpos;
        int ypos;
        unsigned int WidthRet;
        unsigned int HeightRet;
        unsigned int BorderRet;
        unsigned int DepthRet;
        if (!XGetGeometry(Dpy, Pix, &RootRet, &xpos, &ypos, &WidthRet, &HeightRet, &BorderRet, &DepthRet) ||
            WidthRet != (unsigned int)Width || HeightRet != (unsigned int)Height)
        {
            Pix = None;
        }
    }

    if (Pix == None)
    {
        if (OldPix != None)
        {
            XKillClient(Dpy, OldPix);
        }
        Pix = XCreatePixmap(Dpy, Root, (unsigned int)Width, (unsigned int)Height,
                            (unsigned int)DefaultDepth(Dpy, DefaultScreen(Dpy)));
        *created = 1;
    }

    // Always repaint the background colour
    int red = 0;
    int grn = 0;
    int blu = 0;
    size_t Len = strlen(Hex);
    if (Len == 3)
    {
        red = hexVal(Hex[0]) * 17;
        grn = hexVal(Hex[1]) * 17;
        blu = hexVal(Hex[2]) * 17;
    }
    else if (Len == 6)
    {
        red = (hexVal(Hex[0]) << 4) | hexVal(Hex[1]);
        grn = (hexVal(Hex[2]) << 4) | hexVal(Hex[3]);
        blu = (hexVal(Hex[4]) << 4) | hexVal(Hex[5]);
    }
    else
    {
        (void)fprintf(stderr, "Invalid colour: %s\n", Hex);
        exit(EXIT_FAILURE);
    }

    GC GCtx = XCreateGC(Dpy, Pix, 0, NULL);
    XColor Col = {.red = (unsigned short)(red * 257),
                  .green = (unsigned short)(grn * 257),
                  .blue = (unsigned short)(blu * 257),
                  .flags = DoRed | DoGreen | DoBlue};

    XAllocColor(Dpy, DefaultColormap(Dpy, DefaultScreen(Dpy)), &Col);
    XSetForeground(Dpy, GCtx, Col.pixel);
    XFillRectangle(Dpy, Pix, GCtx, 0, 0, (unsigned int)Width, (unsigned int)Height);
    XFreeGC(Dpy, GCtx);

    return Pix;
}

// Parse a 3- or 6-digit hex colour string into R/G/B bytes.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
static void hexToRGB(const char *Hex, int *Red, int *Green, int *Blue)
{
    size_t Len = strlen(Hex);
    if (Len == 3)
    {
        *Red   = hexVal(Hex[0]) * 17;
        *Green = hexVal(Hex[1]) * 17;
        *Blue  = hexVal(Hex[2]) * 17;
    }
    else if (Len == 6)
    {
        *Red   = (hexVal(Hex[0]) << 4) | hexVal(Hex[1]);
        *Green = (hexVal(Hex[2]) << 4) | hexVal(Hex[3]);
        *Blue  = (hexVal(Hex[4]) << 4) | hexVal(Hex[5]);
    }
    else
    {
        (void)fprintf(stderr, "Invalid colour: %s\n", Hex);
        exit(EXIT_FAILURE);
    }
}

// Resize image to target dimensions and render onto pixmap, blending alpha.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
static void renderImage(Display *Dpy, Pixmap Pix, const unsigned char *ImgData, int ImgW, int ImgH, int DstX,
                        int DstY, int NewW, int NewH, const char *Hex)
{
    if (NewW <= 0 || NewH <= 0)
    {
        return;
    }

    int bgR;
    int bgG;
    int bgB;
    hexToRGB(Hex, &bgR, &bgG, &bgB);

    int Scr = DefaultScreen(Dpy);

    unsigned char *Resized = (unsigned char *)ImgData;
    if (ImgW != NewW || ImgH != NewH)
    {
        Resized = malloc((size_t)NewW * (size_t)NewH * 4);
        if (!Resized)
        {
            die("malloc");
        }
        if (!stbir_resize_uint8_linear(ImgData, ImgW, ImgH, 0, Resized, NewW, NewH, 0, STBIR_RGBA))
        {
            die("stb_image_resize");
        }
    }

    Visual *Vis = DefaultVisual(Dpy, Scr);
    int Depth = DefaultDepth(Dpy, Scr);
    XImage *XImg =
        XCreateImage(Dpy, Vis, (unsigned int)Depth, ZPixmap, 0, NULL, (unsigned int)NewW, (unsigned int)NewH, 32, 0);
    if (!XImg)
    {
        die("XCreateImage");
    }
    XImg->data = malloc((size_t)XImg->bytes_per_line * (size_t)NewH);
    if (!XImg->data)
    {
        die("malloc");
    }

    for (int YIdx = 0; YIdx < NewH; ++YIdx)
    {
        for (int XIdx = 0; XIdx < NewW; ++XIdx)
        {
            int Idx = (YIdx * NewW + XIdx) * 4;
            int ValR = Resized[Idx];
            int ValG = Resized[Idx + 1];
            int ValB = Resized[Idx + 2];
            int ValA = Resized[Idx + 3];

            if (ValA != 255)
            {
                ValR = (ValR * ValA + bgR * (255 - ValA)) / 255;
                ValG = (ValG * ValA + bgG * (255 - ValA)) / 255;
                ValB = (ValB * ValA + bgB * (255 - ValA)) / 255;
            }

            unsigned long Pixel = (((unsigned long)ValR * Vis->red_mask / 255) & Vis->red_mask) |
                                  (((unsigned long)ValG * Vis->green_mask / 255) & Vis->green_mask) |
                                  (((unsigned long)ValB * Vis->blue_mask / 255) & Vis->blue_mask);

            XPutPixel(XImg, XIdx, YIdx, Pixel);
        }
    }

    GC GCtx = XCreateGC(Dpy, Pix, 0, NULL);
    XPutImage(Dpy, Pix, GCtx, XImg, 0, 0, DstX, DstY, (unsigned int)NewW, (unsigned int)NewH);
    XFreeGC(Dpy, GCtx);

    XDestroyImage(XImg);
    if (Resized != ImgData)
    {
        free(Resized);
    }
}

// Core wallpaper routine
// NOLINTNEXTLINE(readability-function-size)
static void setWallpaper(const WallpaperConfig *Cfg)
{
    Display *Dpy = XOpenDisplay(NULL);
    if (!Dpy)
    {
        die("XOpenDisplay");
    }

    const int Scr = DefaultScreen(Dpy);
    const Window Root = RootWindow(Dpy, Scr);
    const int ScrW = DisplayWidth(Dpy, Scr);
    const int ScrH = DisplayHeight(Dpy, Scr);

    int created = 0;
    Pixmap Pix = getOrCreateRootPixmap(Dpy, Root, ScrW, ScrH, Cfg->BgColor, &created);

    int ImgW = 0;
    int ImgH = 0;
    int Channels = 0;
    unsigned char *ImgData = stbi_load(Cfg->Path, &ImgW, &ImgH, &Channels, 4);
    if (!ImgData)
    {
        (void)fprintf(stderr, "Cannot load: %s\n", Cfg->Path);
        XCloseDisplay(Dpy);
        exit(EXIT_FAILURE);
    }

    int dstX = 0;
    int dstY = 0;
    int NewW;
    int NewH;
    double Scale = 1.0;
    double scaleX = 1.0;
    double scaleY = 1.0;

    switch (Cfg->Mode)
    {
    case WM_Center:
        dstX = ((ScrW - ImgW) / 2) + Cfg->OffsetX;
        dstY = ((ScrH - ImgH) / 2) + Cfg->OffsetY;
        renderImage(Dpy, Pix, ImgData, ImgW, ImgH, dstX, dstY, ImgW, ImgH, Cfg->BgColor);
        break;

    case WM_Fill:
        scaleX = (double)ScrW / ImgW;
        scaleY = (double)ScrH / ImgH;
        Scale = (scaleX > scaleY) ? scaleX : scaleY;
        NewW = (int)(ImgW * Scale);
        NewH = (int)(ImgH * Scale);
        dstX = ((ScrW - NewW) / 2) + Cfg->OffsetX;
        dstY = ((ScrH - NewH) / 2) + Cfg->OffsetY;
        renderImage(Dpy, Pix, ImgData, ImgW, ImgH, dstX, dstY, NewW, NewH, Cfg->BgColor);
        break;

    case WM_Max:
        scaleX = (double)ScrW / ImgW;
        scaleY = (double)ScrH / ImgH;
        Scale = (scaleX < scaleY) ? scaleX : scaleY;
        NewW = (int)(ImgW * Scale);
        NewH = (int)(ImgH * Scale);
        dstX = (ScrW - NewW) / 2;
        dstY = (ScrH - NewH) / 2;
        renderImage(Dpy, Pix, ImgData, ImgW, ImgH, dstX, dstY, NewW, NewH, Cfg->BgColor);
        break;

    case WM_Scale:
        renderImage(Dpy, Pix, ImgData, ImgW, ImgH, 0, 0, ScrW, ScrH, Cfg->BgColor);
        break;

    case WM_Tile: {
        Pixmap tile =
            XCreatePixmap(Dpy, Pix, (unsigned int)ImgW, (unsigned int)ImgH, (unsigned int)DefaultDepth(Dpy, Scr));

        GC initGC = XCreateGC(Dpy, Pix, 0, NULL);
        XCopyArea(Dpy, Pix, tile, initGC, 0, 0, (unsigned int)ImgW, (unsigned int)ImgH, 0, 0);
        XFreeGC(Dpy, initGC);

        renderImage(Dpy, tile, ImgData, ImgW, ImgH, 0, 0, ImgW, ImgH, Cfg->BgColor);

        GC gctx = XCreateGC(Dpy, Pix, 0, NULL);
        XSetTile(Dpy, gctx, tile);
        XSetFillStyle(Dpy, gctx, FillTiled);
        XSetTSOrigin(Dpy, gctx, 0, 0);

        XFillRectangle(Dpy, Pix, gctx, 0, 0, (unsigned int)ScrW, (unsigned int)ScrH);

        XFreeGC(Dpy, gctx);
        XFreePixmap(Dpy, tile);
        break;
    }

    default:
        (void)fprintf(stderr, "unhandled mode\n");
        abort();
    }

    static Atom AtomRoot = None;
    static Atom AtomSetroot = None;

    if (AtomRoot == None)
    {
        AtomRoot = XInternAtom(Dpy, "_XROOTPMAP_ID", False);
        AtomSetroot = XInternAtom(Dpy, "_XSETROOT_ID", False);
    }

    XChangeProperty(Dpy, Root, AtomRoot, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&Pix, 1);
    XChangeProperty(Dpy, Root, AtomSetroot, XA_PIXMAP, 32, PropModeReplace, (unsigned char *)&Pix, 1);

    XSetWindowBackgroundPixmap(Dpy, Root, Pix);
    XClearWindow(Dpy, Root);
    XFlush(Dpy);

    if (created)
    {
        XSetCloseDownMode(Dpy, RetainPermanent);
    }

    stbi_image_free(ImgData);

    XCloseDisplay(Dpy);
}

// argp option definitions
static struct argp_option options[] = {{"mode", 'm', "MODE", 0, "Display mode (center/fill/max/scale/tile)", 0},
                                       {"color", 'c', "HEX", 0, "Background colour (hex notation)", 0},
                                       {"offset-x", 'x', "N", 0, "Horizontal offset (fill/center only)", 0},
                                       {"offset-y", 'y', "N", 0, "Vertical offset (fill/center only)", 0},
                                       {0}};

static error_t parse_opt(int Key, char *Arg, struct argp_state *State)
{
    Arguments *Args = State->input;
    char *End;

    switch (Key)
    {
    case 'm':
        Args->ModeStr = Arg;
        Args->HasMode = 1;
        break;

    case 'c': {
        size_t Len = strlen(Arg);
        if (!(Len == 3 || Len == 6) || strspn(Arg, "0123456789aAbBcCdDeEfF") != Len)
        {
            argp_error(State, "Colour must be RGB or RRGGBB");
        }
        Args->Color = Arg;
        break;
    }

    case 'x':
        Args->OffsetX = (int)strtol(Arg, &End, 10);
        if (*End != '\0')
        {
            argp_error(State, "Invalid X offset: %s", Arg);
        }
        Args->HasOffsetX = 1;
        break;

    case 'y':
        Args->OffsetY = (int)strtol(Arg, &End, 10);
        if (*End != '\0')
        {
            argp_error(State, "Invalid Y offset: %s", Arg);
        }
        Args->HasOffsetY = 1;
        break;

    case ARGP_KEY_ARG:
        if (Args->Image)
        {
            argp_error(State, "Too many arguments");
        }
        Args->Image = Arg;
        break;

    default:
        return ARGP_ERR_UNKNOWN;
    }

    return 0;
}

static struct argp argp = {options, parse_opt, args_doc, doc, NULL, NULL, NULL};

// Main entry point
int main(int Argc, char *Argv[])
{
    WallpaperConfig Cfg = {.Mode = WM_Fill};
    strCopy(Cfg.BgColor, sizeof(Cfg.BgColor), "000000", strlen("000000"));

    Arguments Args = {0};

    argp_parse(&argp, Argc, Argv, 0, NULL, &Args);

    if (Args.Color)
    {
        strCopy(Cfg.BgColor, sizeof(Cfg.BgColor), Args.Color, strlen(Args.Color));
    }

    if (Args.Image)
    {
        if (!realpath(Args.Image, Cfg.Path))
        {
            die("realpath");
        }

        Cfg.Mode = Args.HasMode ? parseMode(Args.ModeStr) : WM_Fill;

        if (Args.HasOffsetX || Args.HasOffsetY)
        {
            if (Cfg.Mode != WM_Fill && Cfg.Mode != WM_Center)
            {
                (void)fprintf(stderr, "Offset only valid for fill/center modes\n");
                return EXIT_FAILURE;
            }
            Cfg.OffsetX = Args.OffsetX;
            Cfg.OffsetY = Args.OffsetY;
        }
    }
    else if (!loadConfig(&Cfg))
    {
        (void)fprintf(stderr, "No stored configuration\n");
        argp_help(&argp, stderr, ARGP_HELP_STD_USAGE, Argv[0]);
        return EXIT_FAILURE;
    }

    setWallpaper(&Cfg);
    saveConfig(&Cfg);
    return EXIT_SUCCESS;
}
