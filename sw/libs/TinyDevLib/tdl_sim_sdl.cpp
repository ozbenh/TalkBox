/*
 * The simulator's window, drawn with SDL3. See tdl_sim_sdl.h.
 *
 * The SDL (main) thread owns the window, renderer, textures and fonts.
 * The application thread only touches SimState, under its lock, and
 * wakes the SDL thread with SDL_PushEvent(), which is safe from any
 * thread.
 *
 * The window: a grey panel, the display sunk into it behind a black
 * margin, and the buttons, if any, in a row below.
 */

#include <algorithm>
#include <cmath>
#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <fontconfig/fontconfig.h>

#include "tdl_common.h"
#include "tdl_gpio_sim.h"
#include "tdl_sim_board.h"
#include "tdl_sim_sdl.h"

using Tdl::Sim::Button;
using Tdl::Sim::WindowConfig;
using Tdl::Sim::Input;

namespace {
	struct SimState {
		/* Our SDL event types */
		Uint32			ev_open;
		Uint32			ev_frame;

		std::string		title;

		std::mutex		lock;
		/* Set by window_open(). open_result: 0 not asked or pending,
		 * 1 open, -1 failed
		 */
		WindowConfig		config;
		int			open_result;
		std::condition_variable	opened;
		/* Last frame from window_show(), 0x00RRGGBB */
		std::vector<uint32_t>	frame;

		/* An ev_frame is queued and not handled yet */
		std::atomic<bool>	frame_pending;

		/* The display's panel is on */
		std::atomic<bool>	panel_on;

		/* Who gets the captured input, under the lock */
		Tdl::Sim::InputHandler	input;
		void *			input_ctx;
	};

	/* Set by sdl_setup() before the application thread starts, never
	 * freed: when the window is closed, run() returns while the
	 * application thread is still running, and exit-time destructors
	 * must not free this under it.
	 */
	SimState *s_state;

	/*
	 * Everything below is for the SDL thread only. Once the window is
	 * open, the config doesn't change, so it is read without the lock.
	 */

	struct ButtonView {
		const Button *	button;
		SDL_Keycode	keycode;	/* SDLK_UNKNOWN for none */
		SDL_FRect	rect;
		TTF_Font *	font;
		SDL_Texture *	label;		/* Rendered for label_size */
		int		label_size;
		bool		pressed;
		bool		latched;	/* Shift-clicked: held until clicked again */
		/* Its driver on the GPIO's net; none for a capture button */
		Tdl::Sim::Pin *	pin;
	};

	SDL_Window *		s_window;
	SDL_Renderer *		s_renderer;
	/* The keyboard and mouse go to the application */
	bool			s_captured;
	SDL_Texture *		s_texture;
	SDL_FRect		s_screen;	/* Where the display's pixels go */
	int			s_scale;
	std::vector<ButtonView>	s_buttons;

	/* The window's own buttons, top right in the border, choose the
	 * lines between the pixels: a light grey grid over every pixel (to
	 * count them), the program's lines (black by default, showing only
	 * between lit pixels), or none. The window starts with the
	 * program's lines if it asked for them, none otherwise.
	 */
	enum LinesMode { LINES_GRID, LINES_PROGRAM, LINES_NONE, LINES_MODES };
	SDL_FRect		s_lines_buttons[LINES_MODES];

	/* "Panel off", above the screen while the panel is off */
	TTF_Font *		s_off_font;
	SDL_Texture *		s_off_label;	/* Rendered for s_off_size */
	int			s_off_size;
	LinesMode		s_lines;
	const uint32_t		GRID_COLOUR = 0xa0a0a0;
	/* Their size, in window pixels: big enough to see the lines, and
	 * the margin above and below them
	 */
	const int		LINES_BUTTON = 24;
	const int		LINES_MARGIN = 6;

	/* Sizes in display pixels, multiplied by the scale */
	const int PANEL = 3;		/* Grey border of the window */
	const int GLASS = 3;		/* Black margin around the pixels */
	const int GAP = 4;		/* Between the display and the buttons */
	const int BUTTON_H = 14;
	const int BUTTON_GAP = 3;	/* Between buttons */

	/* Bevels are thinner, in window pixels */
	int bevel(int scale)
	{
		return std::max(2, scale / 2);
	}

	/* The border above the display: room for the lines buttons */
	int top_border(int scale)
	{
		return std::max(PANEL * scale, LINES_BUTTON + 2 * LINES_MARGIN);
	}

	/* Size of the window's content at a given scale */
	void content_size(const WindowConfig &c, int scale, int &w, int &h)
	{
		w = 2 * PANEL * scale + 2 * bevel(scale) + 2 * GLASS * scale +
			c.width * scale;
		h = top_border(scale) + PANEL * scale + 2 * bevel(scale) +
			2 * GLASS * scale + c.height * scale;
		if (!c.buttons.empty())
			h += (GAP + BUTTON_H) * scale;
	}

	void set_colour(uint32_t rgb)
	{
		SDL_SetRenderDrawColor(s_renderer, (rgb >> 16) & 0xff,
				       (rgb >> 8) & 0xff, rgb & 0xff, 0xff);
	}

	void fill(float x, float y, float w, float h, uint32_t rgb)
	{
		SDL_FRect r = { x, y, w, h };

		set_colour(rgb);
		SDL_RenderFillRect(s_renderer, &r);
	}

	/* Bevel of width b inside rect r: light on top and left, dark on
	 * bottom and right for a raised look, the other way for sunken
	 */
	void draw_bevel(const SDL_FRect &r, float b, bool raised)
	{
		uint32_t light = 0x7a7a7a, dark = 0x1c1c1c;
		uint32_t tl = raised ? light : dark, br = raised ? dark : light;

		fill(r.x, r.y, r.w, b, tl);
		fill(r.x, r.y, b, r.h, tl);
		fill(r.x, r.y + r.h - b, r.w, b, br);
		fill(r.x + r.w - b, r.y, b, r.h, br);
	}

	/* A lines button: pressed in when it is the mode in use. It shows
	 * 4 by 4 pixels, the middle 2 by 2 lit and the ring around them off,
	 * with its mode's lines between them.
	 */
	void draw_lines_button(const SDL_FRect &r, LinesMode mode, int b, uint32_t lit)
	{
		float bw = std::max(1, b / 2);
		float cell = std::floor((r.w - 2 * bw - 4) / 4);
		float x = r.x + (r.w - 4 * cell) / 2, y = r.y + (r.h - 4 * cell) / 2;

		fill(r.x, r.y, r.w, r.h, s_lines == mode ? 0x3a3a3a : 0x505050);
		draw_bevel(r, bw, s_lines != mode);
		fill(x, y, 4 * cell, 4 * cell, 0x000000);
		fill(x + cell, y + cell, 2 * cell, 2 * cell, lit);
		if (mode == LINES_NONE)
			return;
		set_colour(mode == LINES_GRID ? GRID_COLOUR : 0x000000);
		for (int i = 1; i < 4; i++) {
			SDL_RenderLine(s_renderer, x + i * cell, y, x + i * cell, y + 4 * cell - 1);
			SDL_RenderLine(s_renderer, x, y + i * cell, x + 4 * cell - 1, y + i * cell);
		}
	}

	TTF_Font *open_font(const std::string &label, float size);

	/* "Panel off" in grey, its top left at x and vertically centred in
	 * a band of height h starting at y
	 */
	void draw_off_label(float x, float y, int h)
	{
		static const char text[] = "Panel off";
		int size = h * 4 / 10;

		if (!s_off_font)
			s_off_font = open_font(text, size);
		if (!s_off_font)
			return;
		if (s_off_size != size) {
			SDL_DestroyTexture(s_off_label);
			s_off_label = nullptr;
			TTF_SetFontSize(s_off_font, size);
			SDL_Color fg = { 0xa0, 0xa0, 0xa0, 0xff };
			SDL_Surface *surf = TTF_RenderText_Blended(s_off_font, text, 0, fg);
			if (surf) {
				s_off_label = SDL_CreateTextureFromSurface(s_renderer, surf);
				SDL_DestroySurface(surf);
			}
			s_off_size = size;
		}
		if (!s_off_label)
			return;

		float tw, th;
		SDL_GetTextureSize(s_off_label, &tw, &th);
		SDL_FRect dst = { x, y + (h - th) / 2, tw, th };
		SDL_RenderTexture(s_renderer, s_off_label, nullptr, &dst);
	}

	/* A font that has the label's characters, through fontconfig */
	TTF_Font *open_font(const std::string &label, float size)
	{
		FcPattern *pat = FcPatternCreate();
		FcCharSet *cs = FcCharSetCreate();
		const char *p = label.c_str();
		Uint32 c;

		while ((c = SDL_StepUTF8(&p, nullptr)) != 0)
			FcCharSetAddChar(cs, c);
		FcPatternAddString(pat, FC_FAMILY, (const FcChar8 *)"sans-serif");
		FcPatternAddCharSet(pat, FC_CHARSET, cs);
		FcConfigSubstitute(nullptr, pat, FcMatchPattern);
		FcDefaultSubstitute(pat);

		FcResult res;
		FcPattern *match = FcFontMatch(nullptr, pat, &res);
		TTF_Font *font = nullptr;
		FcChar8 *file;
		if (match && FcPatternGetString(match, FC_FILE, 0, &file) == FcResultMatch) {
			font = TTF_OpenFont((const char *)file, size);
			if (!font)
				fprintf(stderr, "Font %s: %s\n", file, SDL_GetError());
		} else
			fprintf(stderr, "No font for button \"%s\"\n", label.c_str());

		if (match)
			FcPatternDestroy(match);
		FcCharSetDestroy(cs);
		FcPatternDestroy(pat);
		return font;
	}

	void draw_button(ButtonView &v)
	{
		const Button &b = *v.button;
		float bw = bevel(s_scale);
		int size = BUTTON_H * s_scale * 6 / 10;

		fill(v.rect.x, v.rect.y, v.rect.w, v.rect.h,
		     v.pressed ? 0x3a3a3a : 0x505050);
		draw_bevel(v.rect, bw, !v.pressed);

		if (!v.font)
			v.font = open_font(b.label, size);
		if (!v.font)
			return;
		if (v.label_size != size) {
			SDL_DestroyTexture(v.label);
			v.label = nullptr;
			TTF_SetFontSize(v.font, size);
			SDL_Color fg = { (Uint8)(b.colour >> 16), (Uint8)(b.colour >> 8),
					 (Uint8)b.colour, 0xff };
			SDL_Surface *s = TTF_RenderText_Blended(v.font, b.label.c_str(), 0, fg);
			if (s) {
				v.label = SDL_CreateTextureFromSurface(s_renderer, s);
				SDL_DestroySurface(s);
			}
			v.label_size = size;
		}
		if (!v.label)
			return;

		/* Centred, and pushed in a little when pressed */
		float tw, th, push = v.pressed ? bw : 0;
		SDL_GetTextureSize(v.label, &tw, &th);
		SDL_FRect dst = { v.rect.x + (v.rect.w - tw) / 2 + push,
				  v.rect.y + (v.rect.h - th) / 2 + push, tw, th };
		SDL_RenderTexture(s_renderer, v.label, nullptr, &dst);
	}

	/* Lay everything out for the current window size and draw it */
	void present()
	{
		const WindowConfig &c = s_state->config;
		int ow, oh, w, h;

		if (!s_renderer)
			return;
		SDL_GetCurrentRenderOutputSize(s_renderer, &ow, &oh);

		/* The largest integer scale that fits */
		for (s_scale = 1; ; s_scale++) {
			content_size(c, s_scale + 1, w, h);
			if (w > ow || h > oh)
				break;
		}
		content_size(c, s_scale, w, h);

		int s = s_scale, b = bevel(s);
		float x0 = (ow - w) / 2, y0 = (oh - h) / 2;
		SDL_FRect frame = { x0 + PANEL * s, y0 + top_border(s),
				    (float)(2 * b + 2 * GLASS * s + c.width * s),
				    (float)(2 * b + 2 * GLASS * s + c.height * s) };

		/* Panel, then the display sunk into it */
		fill(0, 0, ow, oh, 0x3c3c3c);
		draw_bevel(frame, b, false);
		fill(frame.x + b, frame.y + b, frame.w - 2 * b, frame.h - 2 * b, 0);
		s_screen = { frame.x + b + GLASS * s, frame.y + b + GLASS * s,
			     (float)(c.width * s), (float)(c.height * s) };

		/* Panel off: the screen stays black, with a label above it,
		 * at the left of the border
		 */
		bool panel_on = s_state->panel_on;
		if (panel_on)
			SDL_RenderTexture(s_renderer, s_texture, nullptr, &s_screen);
		else
			draw_off_label(frame.x, y0, top_border(s));

		/* The lines buttons, above the display, flush with its
		 * frame's right edge
		 */
		for (int i = 0; i < LINES_MODES; i++) {
			s_lines_buttons[i] = { frame.x + frame.w - (LINES_MODES - i) * (LINES_BUTTON + 2) + 2,
					       y0 + (top_border(s) - LINES_BUTTON) / 2,
					       (float)LINES_BUTTON, (float)LINES_BUTTON };
			draw_lines_button(s_lines_buttons[i], (LinesMode)i, b, c.lit_colour);
		}

		/* Hairlines between the pixels, if the pixels are at least
		 * 2 window pixels
		 */
		if (panel_on && s_lines != LINES_NONE && s >= 2) {
			set_colour(s_lines == LINES_GRID ? GRID_COLOUR : c.grid_colour);
			for (int i = 1; i < c.width; i++) {
				float x = s_screen.x + i * s;
				SDL_RenderLine(s_renderer, x, s_screen.y,
					       x, s_screen.y + s_screen.h - 1);
			}
			for (int i = 1; i < c.height; i++) {
				float y = s_screen.y + i * s;
				SDL_RenderLine(s_renderer, s_screen.x, y,
					       s_screen.x + s_screen.w - 1, y);
			}
		}

		/* Buttons, sharing the width of the display's frame */
		if (!s_buttons.empty()) {
			int n = s_buttons.size();
			float gap = BUTTON_GAP * s;
			float bw = (frame.w - (n - 1) * gap) / n;
			float by = frame.y + frame.h + GAP * s;

			for (int i = 0; i < n; i++) {
				s_buttons[i].rect = { frame.x + i * (bw + gap), by,
						      bw, (float)(BUTTON_H * s) };
				draw_button(s_buttons[i]);
			}
		}

		SDL_RenderPresent(s_renderer);
	}

	/* The level a button drives, pressed or released */
	Tdl::Sim::Pin::State button_state(const Button &b, bool pressed)
	{
		return pressed == b.active_high ? Tdl::Sim::Pin::DRIVE_HIGH
						: Tdl::Sim::Pin::DRIVE_LOW;
	}

	void press(ButtonView &v, bool pressed)
	{
		v.pressed = pressed;
		if (v.pin)
			v.pin->set(button_state(*v.button, pressed));
	}

	/* To the application's input handler */
	void deliver(const Input &in)
	{
		Tdl::Sim::InputHandler handler;
		void *ctx;
		{
			std::lock_guard<std::mutex> l(s_state->lock);
			handler = s_state->input;
			ctx = s_state->input_ctx;
		}
		if (handler)
			handler(&in, ctx);
	}

	/* Capture the keyboard and mouse, or let go of them. The title says
	 * how to let go
	 */
	void capture(bool on)
	{
		if (on == s_captured || !s_window)
			return;
		s_captured = on;
		SDL_SetWindowRelativeMouseMode(s_window, on);
		SDL_SetWindowKeyboardGrab(s_window, on);
		std::string title = s_state->title;
		if (on)
			title += " - keyboard and mouse captured, " TDL_SIM_RELEASE_KEYS " to release";
		SDL_SetWindowTitle(s_window, title.c_str());
		for (ButtonView &v : s_buttons)
			if (v.button->capture)
				v.pressed = on;
		deliver({ Input::CAPTURE, on, 0, 0, 0 });
		present();
	}

	/* An SDL event while captured. True if it was input */
	bool captured_event(const SDL_Event &ev)
	{
		switch (ev.type) {
		case SDL_EVENT_KEY_DOWN:
			/* Ctrl+Alt+G lets go */
			if (ev.key.key == SDLK_G && (ev.key.mod & SDL_KMOD_CTRL) &&
			    (ev.key.mod & SDL_KMOD_ALT)) {
				capture(false);
				return true;
			}
			/* fall through */
		case SDL_EVENT_KEY_UP:
			if (!ev.key.repeat)
				deliver({ Input::KEY, ev.type == SDL_EVENT_KEY_DOWN,
					  (unsigned int)ev.key.scancode, 0, 0 });
			return true;
		case SDL_EVENT_MOUSE_MOTION:
			deliver({ Input::MOTION, false, 0, ev.motion.xrel, ev.motion.yrel });
			return true;
		case SDL_EVENT_MOUSE_BUTTON_DOWN:
		case SDL_EVENT_MOUSE_BUTTON_UP:
			deliver({ Input::BUTTON, ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN,
				  ev.button.button, 0, 0 });
			return true;
		case SDL_EVENT_WINDOW_FOCUS_LOST:
			capture(false);
			return true;
		}
		return false;
	}

	/* A click presses a button until the mouse button is released; a
	 * shift-click latches it pressed, or releases it if it was latched,
	 * so that several can be held at once
	 */
	void mouse_down(float x, float y, bool shift)
	{
		SDL_FPoint p = { x, y };

		for (int i = 0; i < LINES_MODES; i++)
			if (SDL_PointInRectFloat(&p, &s_lines_buttons[i])) {
				s_lines = (LinesMode)i;
				present();
				return;
			}

		for (ButtonView &v : s_buttons)
			if (SDL_PointInRectFloat(&p, &v.rect)) {
				if (v.button->capture) {
					capture(true);
					return;
				}
				if (shift) {
					v.latched = !v.latched;
					press(v, v.latched);
				} else {
					/* Held by the mouse now: released with it */
					v.latched = false;
					press(v, true);
				}
				present();
				return;
			}
	}

	/* A button's key, down or up. Auto-repeat changes nothing */
	void key(SDL_Keycode keycode, bool down, bool repeat)
	{
		if (repeat || keycode == SDLK_UNKNOWN)
			return;
		for (ButtonView &v : s_buttons)
			if (!v.button->capture && v.keycode == keycode && v.pressed != down) {
				v.latched = false;
				press(v, down);
				present();
				return;
			}
	}

	/* A button stays pressed until the mouse button is released,
	 * wherever the pointer is then; a latched one stays pressed
	 */
	void release_all()
	{
		bool any = false;

		for (ButtonView &v : s_buttons)
			if (v.pressed && !v.button->capture && !v.latched) {
				press(v, false);
				any = true;
			}
		if (any)
			present();
	}

	/* With s->lock held */
	bool open_window(SimState *s)
	{
		const WindowConfig &c = s->config;
		int w, h;

		if (!TTF_Init()) {
			fprintf(stderr, "TTF_Init: %s\n", SDL_GetError());
			return false;
		}

		/* Start at an integer scale around 640 pixels wide or high */
		content_size(c, std::max(1, 640 / std::max(c.width, c.height)), w, h);
		if (!SDL_CreateWindowAndRenderer(s->title.c_str(), w, h,
						 SDL_WINDOW_RESIZABLE,
						 &s_window, &s_renderer)) {
			fprintf(stderr, "SDL window: %s\n", SDL_GetError());
			return false;
		}
		s_texture = SDL_CreateTexture(s_renderer, SDL_PIXELFORMAT_XRGB8888,
					      SDL_TEXTUREACCESS_STREAMING,
					      c.width, c.height);
		if (!s_texture) {
			fprintf(stderr, "SDL texture: %s\n", SDL_GetError());
			SDL_DestroyRenderer(s_renderer);
			SDL_DestroyWindow(s_window);
			s_renderer = nullptr;
			s_window = nullptr;
			return false;
		}
		SDL_SetTextureScaleMode(s_texture, SDL_SCALEMODE_NEAREST);
		SDL_UpdateTexture(s_texture, nullptr, s->frame.data(), c.width * 4);

		for (const Button &b : c.buttons) {
			SDL_Keycode keycode = SDLK_UNKNOWN;

			if (!b.key.empty()) {
				keycode = SDL_GetKeyFromName(b.key.c_str());
				if (keycode == SDLK_UNKNOWN)
					fprintf(stderr, "No key named \"%s\"\n", b.key.c_str());
			}
			/* Released, from the start */
			Tdl::Sim::Pin *pin = nullptr;
			Tdl::Sim::Net *net = b.capture ? nullptr : Tdl::Sim::gpio_net(b.gpio);
			if (net)
				pin = new Tdl::Sim::Pin(net, b.label.c_str(), button_state(b, false));
			s_buttons.push_back({ &b, keycode, {}, nullptr, nullptr, 0, false, false, pin });
		}
		present();
		return true;
	}
}

bool Tdl::Sim::window_open(const WindowConfig &config)
{
	SimState *s = s_state;

	if (!s || config.width <= 0 || config.height <= 0)
		return false;

	std::unique_lock<std::mutex> l(s->lock);

	/* Only one window */
	if (s->config.width)
		return false;
	s->config = config;
	s->frame.assign((size_t)config.width * config.height, 0);

	SDL_Event ev;
	SDL_zero(ev);
	ev.type = s->ev_open;
	if (!SDL_PushEvent(&ev))
		return false;
	s->opened.wait(l, [s] { return s->open_result != 0; });
	return s->open_result > 0;
}

/* Have the SDL thread show the window again. One queued event is
 * enough: it shows the latest state.
 */
static void post_frame(SimState *s)
{
	if (s->frame_pending.exchange(true))
		return;

	SDL_Event ev;
	SDL_zero(ev);
	ev.type = s->ev_frame;
	if (!SDL_PushEvent(&ev))
		s->frame_pending = false;
}

void Tdl::Sim::window_show(const uint32_t *pixels)
{
	SimState *s = s_state;

	if (!s)
		return;
	{
		std::lock_guard<std::mutex> l(s->lock);
		if (s->open_result <= 0)
			return;
		memcpy(s->frame.data(), pixels, s->frame.size() * sizeof(uint32_t));
	}
	post_frame(s);
}

void Tdl::Sim::window_panel(bool on)
{
	SimState *s = s_state;

	if (!s || s->panel_on.exchange(on) == on)
		return;
	post_frame(s);
}

/* Called by Tdl::run(), on the main thread, before the application
 * thread starts
 */
bool Tdl::Sim::sdl_setup(const char *title)
{
	Uint32 ev_base = SDL_RegisterEvents(2);
	if (!ev_base) {
		fprintf(stderr, "SDL_RegisterEvents: %s\n", SDL_GetError());
		return false;
	}

	SimState *s = new SimState();
	s->ev_open = ev_base;
	s->ev_frame = ev_base + 1;
	s->title = title;
	s->config.width = 0;
	s->config.height = 0;
	s->open_result = 0;
	s->frame_pending = false;
	s->panel_on = true;
	s->input = nullptr;
	s->input_ctx = nullptr;
	s_state = s;
	return true;
}

/* Called by Tdl::run(), on the main thread, for each SDL event but the
 * end of the program
 */
void Tdl::Sim::sdl_event(const SDL_Event *event)
{
	SimState *s = s_state;
	SDL_Event ev = *event;

	if (s_captured && captured_event(ev))
		return;
	if (ev.type == s->ev_open) {
		std::lock_guard<std::mutex> l(s->lock);
		s_lines = s->config.grid ? LINES_PROGRAM : LINES_NONE;
		s->open_result = open_window(s) ? 1 : -1;
		s->opened.notify_all();
	} else if (ev.type == s->ev_frame) {
		s->frame_pending = false;
		if (s_texture) {
			std::lock_guard<std::mutex> l(s->lock);
			SDL_UpdateTexture(s_texture, nullptr, s->frame.data(),
					  s->config.width * 4);
		}
		present();
	} else if (ev.type == SDL_EVENT_WINDOW_EXPOSED ||
		   ev.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED) {
		present();
	} else if (ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN &&
		   ev.button.button == SDL_BUTTON_LEFT && s_renderer) {
		SDL_ConvertEventToRenderCoordinates(s_renderer, &ev);
		mouse_down(ev.button.x, ev.button.y, SDL_GetModState() & SDL_KMOD_SHIFT);
	} else if (ev.type == SDL_EVENT_KEY_DOWN || ev.type == SDL_EVENT_KEY_UP) {
		key(ev.key.key, ev.type == SDL_EVENT_KEY_DOWN, ev.key.repeat);
	} else if ((ev.type == SDL_EVENT_MOUSE_BUTTON_UP &&
		    ev.button.button == SDL_BUTTON_LEFT) ||
		   ev.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
		release_all();
	}
}

void Tdl::Sim::set_input_handler(InputHandler handler, void *ctx)
{
	SimState *s = s_state;

	if (!s)
		return;
	std::lock_guard<std::mutex> l(s->lock);
	s->input = handler;
	s->input_ctx = ctx;
}
