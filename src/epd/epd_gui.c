
#include "epd.h"


/******************************************************************************/


// Framebuffer parameters.
// The biggest supported panel is 296x128 which needs 296*16 = 4736 bytes.
// fb_bytes is the amount actually used for the detected panel (<= FB_SIZE).
int fb_w;
int fb_h;

#define FB_SIZE 4736
u8 fb_bw[FB_SIZE];
u8 fb_rr[FB_SIZE];

// Logical (rotated) canvas size, set by select_layout().
int ui_w;
int ui_h;
int fb_bytes;


/******************************************************************************/


void draw_pixel(int x, int y, int color)
{
	int nx, ny;
	int rmode = scr_mode&0x03;

	if(rmode==0){
		nx = x;
		ny = y;
	}else if(rmode==1){
		nx = scr_w-1-y;
		ny = x;
	}else if(rmode==2){
		nx = scr_w-1-x;
		ny = scr_h-1-y;
	}else{
		nx = y;
		ny = scr_h-1-x;
	}
	if(scr_mode&MIRROR_H){
		nx += scr_padding;
	}

	if(nx<0 || ny<0 || nx>=scr_w || ny>=scr_h)
		return;

	int byte_pos = ny*line_bytes+(nx>>3);
	if(byte_pos<0 || byte_pos>=fb_bytes)
		return;
	int bit_mask = 0x80>>(nx&7);

	if(color==ERASE){
		fb_bw[byte_pos] |=  bit_mask;
		fb_rr[byte_pos] &= ~bit_mask;
		return;
	}

	if(color!=WHITE){
		fb_bw[byte_pos] &= ~bit_mask;
	}else{
		fb_bw[byte_pos] |=  bit_mask;
	}

	if(scr_mode&EPD_BWR){
		if(color==RED){
			fb_rr[byte_pos] |=  bit_mask;
		}else{
			fb_rr[byte_pos] &= ~bit_mask;
		}
	}
}


void draw_hline(int y, int x1, int x2, int color)
{
	int x, tmp;
	if(x1>x2){
		tmp = x1;
		x1 = x2;
		x2 = tmp;
	}

	for(x=x1; x<=x2; x+=1){
		draw_pixel(x, y, color);
	}
}


void draw_vline(int x, int y1, int y2, int color)
{
	int y, tmp;
	if(y1>y2){
		tmp = y1;
		y1 = y2;
		y2 = tmp;
	}

	for(y=y1; y<=y2; y+=1){
		draw_pixel(x, y, color);
	}
}


void draw_rect(int x1, int y1, int x2, int y2, int color)
{
	draw_hline(y1, x1, x2, color);
	draw_hline(y2, x1, x2, color);
	draw_vline(x1, y1, y2, color);
	draw_vline(x2, y1, y2, color);
}


void draw_box(int x1, int y1, int x2, int y2, int color)
{
	int y;

	for(y=y1; y<=y2; y++){
		draw_hline(y, x1, x2, color);
	}
}


// Draw a 1bpp image (MSB first, rows padded to byte width).
void draw_bitmap_mono(int x, int y, int w, int h, const u8 *data, int color)
{
	int r, c;
	int lsize = (w+7)>>3;

	for(r=0; r<h; r++){
		for(c=0; c<w; c++){
			if(data[r*lsize+(c>>3)] & (0x80>>(c&7))){
				draw_pixel(x+c, y+r, color);
			}
		}
	}
}


/******************************************************************************/


#include "sfont.h"
#include "sfontm.h"
#include "sfontd.h"
#include "font50.h"
// font66.h (3.65 KB, 2.9"+ only) replaced with F_DSEG7_50 fallback to keep OTA binary < 64 KB.

// 0: small text (13px), 1: 50px 7-seg, 2: small text, 3: 50px fallback,
// 4: medium digits (26px), 5: tiny digits (10px, compact calendar)
const u8 *font_list[6] = {
	sfont,
	F_DSEG7_50,
	sfont,
	F_DSEG7_50,
	sfontm,
	sfontd,
};

const u8 *current_font = (u8*)sfont;

int select_font(int id)
{
	if(id<0 || id>=6)
		id = 0;
	current_font = font_list[id];
	return 0;
}


static const u8 *find_font(const u8 *font, int ucs)
{
	int lo = 0;
	int hi = *(u16*)font - 1;

	while(lo<=hi){
		int mid = (lo+hi)>>1;
		int cu = *(u16*)(font+2+mid*4+0);

		if(cu==ucs){
			int offset = *(u16*)(font+2+mid*4+2);
			return font+offset;
		}
		if(cu<ucs)
			lo = mid+1;
		else
			hi = mid-1;
	}

	return NULL;
}


int fb_draw_font_info(int x, int y, const u8 *font_data, int color)
{
	int r, c;

	int ft_adv = font_data[0];
	int ft_bw  = font_data[1];
	int ft_bh  = font_data[2];
	int ft_bx  = (signed char)font_data[3];
	int ft_by  = (signed char)font_data[4];
	int ft_lsize = (ft_bw+7)/8;
	font_data += 5;

	x += ft_bx;
	y += ft_by;

	for (r=0; r<ft_bh; r++) {
		for (c=0; c<ft_bw; c++) {
			if(font_data[c>>3] & (0x80>>(c&7))){
				draw_pixel(x+c, y, color);
			}
		}
		font_data += ft_lsize;
		y += 1;
	}

	return ft_adv;
}


int fb_draw_font(int x, int y, int ucs, int color)
{
	const u8 *font_data = find_font(current_font, ucs);

	if(font_data==NULL){
		// Missing glyph: advance a little so text never runs backwards.
		return 4;
	}

	return fb_draw_font_info(x, y, font_data, color);
}


static int utf8_to_ucs(char **ustr)
{
	u8 *str = (u8*)*ustr;
	int ucs = 0;

	if(*str==0){
		return 0;
	}else if(*str<0x80){
		*ustr = (char*)str+1;
		return *str;
	}else if(*str<0xe0){
		ucs = ((str[0]&0x1f)<<6) | (str[1]&0x3f);
		*ustr = (char*)str+2;
		return ucs;
	}else{
		ucs = ((str[0]&0x0f)<<12) | ((str[1]&0x3f)<<6) | (str[2]&0x3f);
		*ustr = (char*)str+3;
		return ucs;
	}
}


static int ucs_advance(int ucs)
{
	const u8 *font_data = find_font(current_font, ucs);
	if(font_data==NULL)
		return 4;
	return font_data[0];
}


// Width in pixels of a UTF-8 string using the current font.
int text_width(char *str)
{
	int w = 0;
	int ch;

	while((ch = utf8_to_ucs(&str))!=0){
		w += ucs_advance(ch);
	}
	return w;
}


void draw_text(int x, int y, char *str, int color)
{
	int ch;

	while((ch = utf8_to_ucs(&str))!=0){
		x += fb_draw_font(x, y, ch, color);
	}
}


static int utf8_char_len(char *s)
{
	u8 c = (u8)*s;
	if(c==0) return 0;
	if(c<0x80) return 1;
	if(c<0xe0) return 2;
	return 3;
}


// Draw at most n bytes of a UTF-8 string.
static int draw_text_n(int x, int y, char *str, int n, int color)
{
	char *p = str;
	char *end = str+n;

	while(p<end){
		if((u8)*p==0)
			break;
		char *q = p;
		int ch = utf8_to_ucs(&q);
		if(q>end)
			break;
		x += fb_draw_font(x, y, ch, color);
		p = q;
	}
	return x;
}


// Word-wrapped text. Returns the number of lines drawn.
int draw_text_wrapped(int x, int y, int maxw, int line_h, int max_lines, char *str, int color)
{
	int lines = 0;
	char *p = str;

	while(*p && lines<max_lines){
		char *q = p;
		char *brk = NULL;
		int w = 0;

		while(*q){
			char ch;
			char *nq = q;
			int cw;

			ch = *q;
			(void)ch;
			int chlen = utf8_char_len(q);
			if(chlen==0)
				break;

			int cp = 0;
			if(chlen==1){
				cp = (u8)q[0];
			}else if(chlen==2){
				cp = ((q[0]&0x1f)<<6)|(q[1]&0x3f);
			}else{
				cp = ((q[0]&0x0f)<<12)|((q[1]&0x3f)<<6)|(q[2]&0x3f);
			}
			cw = ucs_advance(cp);

			if(w+cw>maxw && q>p)
				break;

			w += cw;
			nq = q+chlen;
			if(*q==' ')
				brk = nq;
			q = nq;
		}

		if(*q && brk && brk>p)
			q = brk;

		draw_text_n(x, y, p, (int)(q-p), color);

		p = q;
		while(*p==' ')
			p += 1;

		y += line_h;
		lines += 1;
	}

	return lines;
}


void select_layout(int xres, int yres)
{
	int n;

	ui_w = xres;
	ui_h = yres;

	// The framebuffer holds physical rows: scr_h * line_bytes.
	n = scr_h*line_bytes;
	if(n>FB_SIZE)
		n = FB_SIZE;
	fb_bytes = n;
}
