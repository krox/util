#include "catch2/catch_test_macros.hpp"

#include "util/geometry.h"
#include "util/random.h"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <set>
#include <utility>
#include <vector>

using namespace util;

namespace {

Vec2i p2(int x, int y) { return Vec2i(x, y); }

bool infinite_triangle(std::array<int, 3> const &t) { return t[0] < 0; }

bool triangle_ccw(Delaunay2D const &dt, std::array<int, 3> const &t)
{
	return orient2d(dt.vertex(t[0]), dt.vertex(t[1]), dt.vertex(t[2])) > 0;
}

std::pair<int, int> undirected(int a, int b)
{
	return a < b ? std::pair<int, int>{a, b} : std::pair<int, int>{b, a};
}

std::vector<int> hull_cycle(Delaunay2D const &dt)
{
	std::vector<int> next(dt.vertex_count(), -1);
	int start = -1;
	for (int t = 0; t < dt.triangle_count(); ++t)
	{
		auto tri = dt.triangle(t);
		if (!infinite_triangle(tri))
			continue;
		CHECK(tri[1] >= 0);
		CHECK(tri[2] >= 0);
		next[tri[2]] = tri[1];
		start = tri[2];
	}

	std::vector<int> hull;
	if (start < 0)
		return hull;
	int cur = start;
	do
	{
		hull.push_back(cur);
		cur = next[cur];
	} while (cur != start && cur >= 0 && (int)hull.size() <= dt.vertex_count());
	return hull;
}

int hull_edge_count(Delaunay2D const &dt)
{
	int h = 0;
	for (int t = 0; t < dt.triangle_count(); ++t)
		if (infinite_triangle(dt.triangle(t)))
			++h;
	return h;
}

int finite_triangle_count(Delaunay2D const &dt)
{
	int n = 0;
	for (int t = 0; t < dt.triangle_count(); ++t)
		if (!infinite_triangle(dt.triangle(t)))
			++n;
	return n;
}

void check_delaunay(Delaunay2D const &dt)
{
	int n = dt.vertex_count();
	int nt = dt.triangle_count();
	auto hull = hull_cycle(dt);

	if (n == 0)
	{
		CHECK(nt == 0);
		return;
	}
	if (n == 1)
	{
		CHECK(nt == 0);
		return;
	}

	bool collinear = nt == 0;
	if (collinear)
	{
		for (int i = 0; i < n; ++i)
			for (int j = i + 1; j < n; ++j)
				for (int k = j + 1; k < n; ++k)
					CHECK(orient2d(dt.vertex(i), dt.vertex(j), dt.vertex(k)) ==
					      0);
		return;
	}

	CHECK(hull.size() >= 3);

	std::set<std::pair<int, int>> edges;
	std::set<std::pair<int, int>> hull_edges;
	for (size_t i = 0; i < hull.size(); ++i)
	{
		int a = hull[i];
		int b = hull[(i + 1) % hull.size()];
		hull_edges.insert(undirected(a, b));
		CHECK(a != b);
	}

	int finite = 0;
	for (int t = 0; t < nt; ++t)
	{
		auto tri = dt.triangle(t);
		auto nbr = dt.neighbors(t);
		if (infinite_triangle(tri))
		{
			CHECK(tri[1] >= 0);
			CHECK(tri[2] >= 0);
			CHECK(hull_edges.count(undirected(tri[1], tri[2])) == 1);
			continue;
		}

		++finite;
		CHECK(triangle_ccw(dt, tri));
		CHECK(tri[0] != tri[1]);
		CHECK(tri[1] != tri[2]);
		CHECK(tri[2] != tri[0]);
		for (int e = 0; e < 3; ++e)
			edges.insert(undirected(tri[e], tri[(e + 1) % 3]));

		for (int i = 0; i < n; ++i)
		{
			if (i == tri[0] || i == tri[1] || i == tri[2])
				continue;
			CHECK(incircle(dt.vertex(tri[0]), dt.vertex(tri[1]),
			               dt.vertex(tri[2]), dt.vertex(i)) <= 0);
			int o1 = orient2d(dt.vertex(tri[0]), dt.vertex(tri[1]),
			                  dt.vertex(i));
			int o2 = orient2d(dt.vertex(tri[1]), dt.vertex(tri[2]),
			                  dt.vertex(i));
			int o3 = orient2d(dt.vertex(tri[2]), dt.vertex(tri[0]),
			                  dt.vertex(i));
			bool strictly_inside = o1 > 0 && o2 > 0 && o3 > 0;
			CHECK_FALSE(strictly_inside);
		}

		for (int e = 0; e < 3; ++e)
			CHECK(nbr[e] >= 0);
	}

	int h = (int)hull.size();
	CHECK(finite == 2 * n - 2 - h);
	CHECK(nt == 2 * n - 2);
	CHECK((int)edges.size() == 3 * n - 3 - h);
	CHECK(hull_edge_count(dt) == h);

	for (auto e : hull_edges)
	{
		int uses = 0;
		for (int t = 0; t < nt; ++t)
		{
			auto tri = dt.triangle(t);
			if (infinite_triangle(tri))
				continue;
			int hits = 0;
			for (int k = 0; k < 3; ++k)
				if (tri[k] == e.first || tri[k] == e.second)
					++hits;
			if (hits == 2)
				++uses;
		}
		CHECK(uses == 1);
	}

	// Hull is convex and CCW, and every non-hull point is strictly inside.
	for (size_t i = 0; i < hull.size(); ++i)
	{
		Vec2i a = dt.vertex(hull[i]);
		Vec2i b = dt.vertex(hull[(i + 1) % hull.size()]);
		Vec2i c = dt.vertex(hull[(i + 2) % hull.size()]);
		CHECK(orient2d(a, b, c) >= 0);
		for (int v = 0; v < n; ++v)
			CHECK(orient2d(a, b, dt.vertex(v)) >= 0);
	}

	for (int t = 0; t < nt; ++t)
	{
		auto tri = dt.triangle(t);
		auto nbr = dt.neighbors(t);
		for (int e = 0; e < 3; ++e)
		{
			int a = tri[(e + 1) % 3];
			int b = tri[(e + 2) % 3];
			CHECK(nbr[e] >= 0);
			CHECK(nbr[e] < nt);
			CHECK(nbr[e] != t);
			auto other = dt.triangle(nbr[e]);
			auto other_n = dt.neighbors(nbr[e]);
			int back = 0;
			int shared = 0;
			for (int f = 0; f < 3; ++f)
			{
				if (other_n[f] == t)
					++back;
				if (other[f] == a || other[f] == b)
					++shared;
			}
			CHECK(back == 1);
			CHECK(shared == 2);
			int opposite = 0;
			for (int f = 0; f < 3; ++f)
			{
				int c = other[(f + 1) % 3];
				int d = other[(f + 2) % 3];
				if (c == b && d == a)
					++opposite;
			}
			CHECK(opposite == 1);

			if (a >= 0 && b >= 0 && hull_edges.count(undirected(a, b)) == 1)
			{
				bool finite_here = !infinite_triangle(tri);
				bool finite_there = !infinite_triangle(other);
				CHECK(finite_here != finite_there);
			}
		}
	}
}

} // namespace

TEST_CASE("orient2d signs", "[geometry]")
{
	CHECK(orient2d(p2(0, 0), p2(1, 0), p2(0, 1)) == 1);
	CHECK(orient2d(p2(0, 0), p2(0, 1), p2(1, 0)) == -1);
	CHECK(orient2d(p2(0, 0), p2(1, 1), p2(2, 2)) == 0);
	CHECK(orient2d(p2(0, 0), p2(2, 0), p2(1, 0)) == 0);
}

TEST_CASE("orient2d full int32 range", "[geometry]")
{
	constexpr int lo = std::numeric_limits<int32_t>::min();
	constexpr int hi = std::numeric_limits<int32_t>::max();
	CHECK(orient2d(p2(lo, lo), p2(hi, lo), p2(lo, hi)) == 1);
	CHECK(orient2d(p2(lo, lo), p2(lo, hi), p2(hi, lo)) == -1);
	CHECK(orient2d(p2(lo, lo), p2(0, 0), p2(hi, hi)) == 0);
	CHECK(orient2d(p2(hi, hi), p2(lo, hi), p2(hi, lo)) == 1);
}

TEST_CASE("incircle signs", "[geometry]")
{
	// Unit circle samples: (1,0), (0,1), (-1,0) is CCW? (1,0)->(0,1)->(-1,0)
	CHECK(orient2d(p2(1, 0), p2(0, 1), p2(-1, 0)) == 1);
	CHECK(incircle(p2(1, 0), p2(0, 1), p2(-1, 0), p2(0, 0)) == 1);
	CHECK(incircle(p2(1, 0), p2(0, 1), p2(-1, 0), p2(0, -1)) == 0);
	CHECK(incircle(p2(1, 0), p2(0, 1), p2(-1, 0), p2(0, -2)) == -1);
	CHECK(incircle(p2(1, 0), p2(0, 1), p2(-1, 0), p2(2, 2)) == -1);
}

TEST_CASE("incircle 2^29 range", "[geometry]")
{
	constexpr int hi = 1 << 29;
	constexpr int lo = -(1 << 29);
	Vec2i a = p2(lo, lo);
	Vec2i b = p2(hi, lo);
	Vec2i c = p2(lo, hi);
	CHECK(orient2d(a, b, c) == 1);
	CHECK(incircle(a, b, c, p2(0, 0)) == 1);
	CHECK(incircle(a, b, c, p2(hi, hi)) == 0); // opposite corner is cocircular

	Delaunay2D dt;
	dt.insert(a);
	dt.insert(b);
	dt.insert(c);
	dt.insert(p2(hi, hi));
	check_delaunay(dt);
}

TEST_CASE("empty and tiny triangulations", "[geometry]")
{
	Delaunay2D dt;
	check_delaunay(dt);

	CHECK(dt.insert(p2(0, 0)) == 0);
	check_delaunay(dt);

	CHECK(dt.insert(p2(2, 0)) == 1);
	check_delaunay(dt);

	CHECK(dt.insert(p2(1, 0)) == 2);
	check_delaunay(dt);
	CHECK(dt.triangle_count() == 0);

	CHECK(dt.insert(p2(1, 1)) == 3);
	check_delaunay(dt);
	CHECK(finite_triangle_count(dt) == 2);
	CHECK(dt.triangle_count() == 6);
}

TEST_CASE("duplicate points are ignored", "[geometry]")
{
	Delaunay2D dt;
	CHECK(dt.insert(p2(4, 5)) == 0);
	CHECK(dt.insert(p2(4, 5)) == 0);
	CHECK(dt.vertex_count() == 1);

	dt.insert(p2(0, 0));
	dt.insert(p2(6, 0));
	dt.insert(p2(3, 4));
	dt.insert(p2(3, 1));
	int n = dt.vertex_count();
	for (int i = 0; i < n; ++i)
		CHECK(dt.insert(dt.vertex(i)) == i);
	CHECK(dt.vertex_count() == n);
	check_delaunay(dt);
}

TEST_CASE("square and interior point", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(0, 0));
	dt.insert(p2(2, 0));
	dt.insert(p2(2, 2));
	dt.insert(p2(0, 2));
	check_delaunay(dt);
	CHECK(finite_triangle_count(dt) == 2);
	CHECK(hull_edge_count(dt) == 4);

	dt.insert(p2(1, 1));
	check_delaunay(dt);
	CHECK(finite_triangle_count(dt) == 4);
	CHECK(hull_edge_count(dt) == 4);
}

TEST_CASE("point on an edge", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(0, 0));
	dt.insert(p2(4, 0));
	dt.insert(p2(0, 4));
	dt.insert(p2(2, 0));
	check_delaunay(dt);
	CHECK(hull_edge_count(dt) == 4);
}

TEST_CASE("point on an interior edge", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(0, 0));
	dt.insert(p2(4, 0));
	dt.insert(p2(4, 4));
	dt.insert(p2(0, 4));
	dt.insert(p2(2, 2));
	check_delaunay(dt);
}

TEST_CASE("exterior point", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(0, 0));
	dt.insert(p2(2, 0));
	dt.insert(p2(1, 2));
	dt.insert(p2(1, -2));
	check_delaunay(dt);
	CHECK(hull_edge_count(dt) == 4);
}

TEST_CASE("exterior point deleting a hull triangle", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(4, 5));
	dt.insert(p2(0, 0));
	dt.insert(p2(6, 0));
	dt.insert(p2(3, 4));
	check_delaunay(dt);
	CHECK(dt.vertex_count() == 4);
}

TEST_CASE("collinear hull extension", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(0, 0));
	dt.insert(p2(2, 0));
	dt.insert(p2(1, 1));
	dt.insert(p2(3, 0));
	check_delaunay(dt);
}

TEST_CASE("clear resets the mesh", "[geometry]")
{
	Delaunay2D dt;
	dt.insert(p2(0, 0));
	dt.insert(p2(1, 0));
	dt.insert(p2(0, 1));
	dt.clear();
	CHECK(dt.vertex_count() == 0);
	CHECK(dt.triangle_count() == 0);
}

TEST_CASE("random incremental delaunay", "[geometry]")
{
	auto rng = xoshiro256(12345);
	for (int trial = 0; trial < 40; ++trial)
	{
		Delaunay2D dt;
		int n = 3 + (int)rng.uniform(25);
		std::set<std::pair<int, int>> used;
		for (int i = 0; i < n; ++i)
		{
			int x = (int)rng.uniform(40) - 20;
			int y = (int)rng.uniform(40) - 20;
			if (!used.insert({x, y}).second)
			{
				--i;
				continue;
			}
			dt.insert(p2(x, y));
			check_delaunay(dt);
		}
		int nv = dt.vertex_count();
		for (int i = 0; i < nv; ++i)
			CHECK(dt.insert(dt.vertex(i)) == i);
		CHECK(dt.vertex_count() == nv);
	}
}

TEST_CASE("random cocircular grid", "[geometry]")
{
	Delaunay2D dt;
	for (int y = 0; y < 5; ++y)
		for (int x = 0; x < 5; ++x)
		{
			dt.insert(p2(x, y));
			check_delaunay(dt);
		}
	CHECK(dt.vertex_count() == 25);
}
