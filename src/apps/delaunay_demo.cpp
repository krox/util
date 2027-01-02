#include "util/geometry.h"
#include "util/random.h"

#include <SDL.h>
#include <fmt/format.h>
#include <cmath>
#include <string>

namespace {

constexpr int kWidth = 960;
constexpr int kHeight = 720;

util::Vec2i from_mouse(int x, int y)
{
	return util::Vec2i(x, kHeight - 1 - y);
}

SDL_Point to_screen(util::Vec2i p)
{
	return SDL_Point{p.x, kHeight - 1 - p.y};
}

bool circumcircle(util::Vec2i a, util::Vec2i b, util::Vec2i c, double &cx,
                  double &cy, double &radius)
{
	double ax = a.x, ay = a.y;
	double bx = b.x, by = b.y;
	double dx = c.x, dy = c.y;
	double d = 2.0 * (ax * (by - dy) + bx * (dy - ay) + dx * (ay - by));
	if (d == 0.0)
		return false;
	double a2 = ax * ax + ay * ay;
	double b2 = bx * bx + by * by;
	double c2 = dx * dx + dy * dy;
	cx = (a2 * (by - dy) + b2 * (dy - ay) + c2 * (ay - by)) / d;
	cy = (a2 * (dx - bx) + b2 * (ax - dx) + c2 * (bx - ax)) / d;
	radius = std::hypot(cx - ax, cy - ay);
	return true;
}

void draw_circle(SDL_Renderer *renderer, double cx, double cy, double radius)
{
	if (!(radius > 0.0) || !std::isfinite(radius))
		return;
	int steps = (int)std::ceil(radius * 0.75);
	if (steps < 24)
		steps = 24;
	if (steps > 256)
		steps = 256;

	SDL_Point prev{};
	for (int i = 0; i <= steps; ++i)
	{
		double ang = (2.0 * M_PI * i) / steps;
		util::Vec2i p((int)std::lround(cx + radius * std::cos(ang)),
		              (int)std::lround(cy + radius * std::sin(ang)));
		SDL_Point cur = to_screen(p);
		if (i > 0)
			SDL_RenderDrawLine(renderer, prev.x, prev.y, cur.x, cur.y);
		prev = cur;
	}
}

void draw_mesh(SDL_Renderer *renderer, util::Delaunay2D const &dt,
               bool show_circles)
{
	SDL_SetRenderDrawColor(renderer, 28, 32, 40, 255);
	SDL_RenderClear(renderer);

	if (show_circles)
	{
		SDL_SetRenderDrawColor(renderer, 70, 130, 110, 255);
		for (int t = 0; t < dt.triangle_count(); ++t)
		{
			auto tri = dt.triangle(t);
			if (tri[0] < 0)
				continue;
			double cx = 0, cy = 0, radius = 0;
			if (circumcircle(dt.vertex(tri[0]), dt.vertex(tri[1]),
			                 dt.vertex(tri[2]), cx, cy, radius))
				draw_circle(renderer, cx, cy, radius);
		}
	}

	SDL_SetRenderDrawColor(renderer, 90, 170, 220, 255);
	for (int t = 0; t < dt.triangle_count(); ++t)
	{
		auto tri = dt.triangle(t);
		if (tri[0] < 0)
			continue;
		SDL_Point pts[4] = {to_screen(dt.vertex(tri[0])),
		                    to_screen(dt.vertex(tri[1])),
		                    to_screen(dt.vertex(tri[2])),
		                    to_screen(dt.vertex(tri[0]))};
		SDL_RenderDrawLines(renderer, pts, 4);
	}

	SDL_SetRenderDrawColor(renderer, 240, 190, 70, 255);
	for (int t = 0; t < dt.triangle_count(); ++t)
	{
		auto tri = dt.triangle(t);
		if (tri[0] < 0)
		{
			SDL_Point a = to_screen(dt.vertex(tri[1]));
			SDL_Point b = to_screen(dt.vertex(tri[2]));
			SDL_RenderDrawLine(renderer, a.x, a.y, b.x, b.y);
		}
	}

	SDL_SetRenderDrawColor(renderer, 240, 240, 240, 255);
	for (int i = 0; i < dt.vertex_count(); ++i)
	{
		SDL_Point s = to_screen(dt.vertex(i));
		SDL_Rect r{s.x - 2, s.y - 2, 5, 5};
		SDL_RenderFillRect(renderer, &r);
	}

	SDL_RenderPresent(renderer);
}

void update_title(SDL_Window *window, util::Delaunay2D const &dt,
                  bool show_circles)
{
	std::string title = fmt::format(
	    "Delaunay2D  vertices={}  triangles={}   click: insert   R: random   C: "
	    "clear   O: circles {}",
	    dt.vertex_count(), dt.triangle_count(), show_circles ? "on" : "off");
	SDL_SetWindowTitle(window, title.c_str());
}

} // namespace

// SDL2 on Linux loads libdbus for the desktop session and unloads it without
// dbus_shutdown(). After the first input event, LeakSanitizer reports those
// D-Bus allocations even though this demo does not own them.
extern "C" char const *__lsan_default_suppressions()
{
	return "leak:libdbus-1.so\n";
}

int main()
{
	if (SDL_Init(SDL_INIT_VIDEO) != 0)
	{
		fmt::print(stderr, "SDL_Init failed: {}\n", SDL_GetError());
		return 1;
	}

	SDL_Window *window = SDL_CreateWindow(
	    "Delaunay2D", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, kWidth,
	    kHeight, SDL_WINDOW_SHOWN);
	if (!window)
	{
		fmt::print(stderr, "SDL_CreateWindow failed: {}\n", SDL_GetError());
		SDL_Quit();
		return 1;
	}

	SDL_Renderer *renderer =
	    SDL_CreateRenderer(window, -1, SDL_RENDERER_ACCELERATED);
	if (!renderer)
		renderer = SDL_CreateRenderer(window, -1, SDL_RENDERER_SOFTWARE);
	if (!renderer)
	{
		fmt::print(stderr, "SDL_CreateRenderer failed: {}\n", SDL_GetError());
		SDL_DestroyWindow(window);
		SDL_Quit();
		return 1;
	}

	util::Delaunay2D dt;
	util::xoshiro256 rng(1);
	bool show_circles = false;
	update_title(window, dt, show_circles);
	draw_mesh(renderer, dt, show_circles);

	bool running = true;
	while (running)
	{
		SDL_Event ev;
		if (!SDL_WaitEvent(&ev))
			break;
		do
		{
			if (ev.type == SDL_QUIT)
				running = false;
			else if (ev.type == SDL_KEYDOWN)
			{
				if (ev.key.keysym.sym == SDLK_ESCAPE)
					running = false;
				else if (ev.key.keysym.sym == SDLK_c)
				{
					dt.clear();
					update_title(window, dt, show_circles);
					draw_mesh(renderer, dt, show_circles);
				}
				else if (ev.key.keysym.sym == SDLK_r)
				{
					int x = (int)rng.uniform(kWidth - 1);
					int y = (int)rng.uniform(kHeight - 1);
					dt.insert(util::Vec2i(x, y));
					update_title(window, dt, show_circles);
					draw_mesh(renderer, dt, show_circles);
				}
				else if (ev.key.keysym.sym == SDLK_o)
				{
					show_circles = !show_circles;
					update_title(window, dt, show_circles);
					draw_mesh(renderer, dt, show_circles);
				}
			}
			else if (ev.type == SDL_MOUSEBUTTONDOWN &&
			         ev.button.button == SDL_BUTTON_LEFT)
			{
				dt.insert(from_mouse(ev.button.x, ev.button.y));
				update_title(window, dt, show_circles);
				draw_mesh(renderer, dt, show_circles);
			}
		} while (SDL_PollEvent(&ev));
	}

	SDL_DestroyRenderer(renderer);
	SDL_DestroyWindow(window);
	SDL_Quit();
	return 0;
}
