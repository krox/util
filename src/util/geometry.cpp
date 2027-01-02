#include "util/geometry.h"

#include <cassert>
#include <cstdint>
#include <utility>

namespace util {
namespace {

int sign_i128(int128 x) { return (x > 0) - (x < 0); }

// |x|,|y| <= 2^29 keeps every incircle intermediate inside signed 128 bits:
// coordinate differences are at most 2^30, lifts and 2x2 minors at most 2^61,
// each lift*minor product at most 2^122, and the three-term sum below 2^124.
constexpr int32_t kCoordLimit = 1 << 29;

bool coord_in_range(Vec2i p)
{
	return p.x >= -kCoordLimit && p.x <= kCoordLimit && p.y >= -kCoordLimit &&
	       p.y <= kCoordLimit;
}

// Order of a and b along the directed line origin -> axis.
//   -1  a comes before b
//    0  a and b have the same projection
//   +1  a comes after b
int compare_collinear(Vec2i origin, Vec2i axis, Vec2i a, Vec2i b)
{
	return sign_i128(dot(a.to<int128>() - b.to<int128>(),
	                     axis.to<int128>() - origin.to<int128>()));
}

// True if p lies on the open segment ab.
bool on_open_segment(Vec2i a, Vec2i b, Vec2i p)
{
	return orient2d(a, b, p) == 0 && compare_collinear(a, b, a, p) < 0 &&
	       compare_collinear(a, b, p, b) < 0;
}

} // namespace

int orient2d(Vec2i a, Vec2i b, Vec2i c)
{
	auto ab = b.to<int128>() - a.to<int128>();
	auto ac = c.to<int128>() - a.to<int128>();
	return sign_i128(cross(ab, ac));
}

int incircle(Vec2i a, Vec2i b, Vec2i c, Vec2i d)
{
	assert(orient2d(a, b, c) > 0);
	assert(coord_in_range(a) && coord_in_range(b) && coord_in_range(c) &&
	       coord_in_range(d));

	auto ad = a.to<int128>() - d.to<int128>();
	auto bd = b.to<int128>() - d.to<int128>();
	auto cd = c.to<int128>() - d.to<int128>();

	int128 det = dot(ad, ad) * cross(bd, cd) + dot(bd, bd) * cross(cd, ad) +
	             dot(cd, cd) * cross(ad, bd);
	return sign_i128(det);
}

void Delaunay2D::clear()
{
	vertices_.clear();
	triangles_.clear();
	hint_ = -1;
}

// Make triangles t0 and t1 neighbours across neighbour slots e0 and e1.
void Delaunay2D::link(int t0, int e0, int t1, int e1)
{
	triangles_[t0].n[e0] = t1;
	triangles_[t1].n[e1] = t0;
}

// Walk neighbour links from hint_ toward p and return the containing triangle.
// Finite triangles use ordinary edge orientations. An infinite triangle
// (-1, b, a) is the exterior half-plane of hull edge a->b; if p is not strictly
// outside that edge the walk continues into the adjacent finite triangle.
int Delaunay2D::locate(Vec2i p) const
{
	int t = hint_;
	if (t < 0 || t >= triangle_count())
		t = 0;

	auto find_exit = [&] {
		Triangle const &tr = triangles_[t];
		if (tr.v[0] < 0)
		{
			if (orient2d(vertices_[tr.v[2]], vertices_[tr.v[1]], p) >= 0)
				return 0;
			else
				return -1;
		}

		for (int i = 0; i < 3; ++i)
			if (orient2d(vertices_[tr.v[(i + 1) % 3]],
			             vertices_[tr.v[(i + 2) % 3]], p) < 0)
				return i;
		return -1;
	};

	for (int step = 0; step <= 2 * triangle_count() + 2; ++step)
	{
		if (int exit = find_exit(); exit >= 0)
			t = triangles_[t].n[exit];
		else
			return t;
	}
	assert(false && "triangle walk failed to locate point");
	return t;
}

// Insert into the degenerate prefix: no triangles yet, so every stored point
// is collinear. Duplicate and collinearity checks may scan those points.
int Delaunay2D::insert_flat(Vec2i p)
{
	for (int i = 0; i < vertex_count(); ++i)
		if (vertices_[i] == p)
			return i;

	int pi = vertex_count();
	vertices_.push_back(p);
	if (pi < 2)
		return pi;

	int a = 0;
	int b = 1;
	while (b < pi && vertices_[a] == vertices_[b])
		++b;
	if (b == pi || orient2d(vertices_[a], vertices_[b], p) == 0)
		return pi;

	util::vector<int> order;
	for (int i = 0; i < pi; ++i)
		order.push_back(i);
	Vec2i origin = vertices_[a];
	Vec2i axis = vertices_[b];
	for (int i = 0; i < (int)order.size(); ++i)
		for (int j = i + 1; j < (int)order.size(); ++j)
			if (compare_collinear(origin, axis, vertices_[order[i]],
			                      vertices_[order[j]]) > 0)
				std::swap(order[i], order[j]);

	int side = orient2d(vertices_[order[0]], vertices_[order[1]], p);
	assert(side != 0);
	for (int i = 0; i + 1 < (int)order.size(); ++i)
	{
		Triangle tr{};
		if (side > 0)
		{
			tr.v[0] = order[i];
			tr.v[1] = order[i + 1];
			tr.v[2] = pi;
		}
		else
		{
			tr.v[0] = order[i + 1];
			tr.v[1] = order[i];
			tr.v[2] = pi;
		}
		tr.n[0] = tr.n[1] = tr.n[2] = -1;
		triangles_.push_back(tr);
	}

	int finite = triangle_count();
	for (int t = 0; t < finite; ++t)
		for (int i = 0; i < 3; ++i)
		{
			int u = triangles_[t].v[(i + 1) % 3];
			int v = triangles_[t].v[(i + 2) % 3];
			bool shared = false;
			for (int s = 0; s < finite; ++s)
				if (s != t && triangles_[s].find_edge(u, v) >= 0)
					shared = true;
			if (shared)
				continue;
			Triangle inf{};
			inf.v[0] = -1;
			inf.v[1] = v;
			inf.v[2] = u;
			inf.n[0] = inf.n[1] = inf.n[2] = -1;
			triangles_.push_back(inf);
		}

	for (int t0 = 0; t0 < triangle_count(); ++t0)
		for (int e0 = 0; e0 < 3; ++e0)
		{
			if (triangles_[t0].n[e0] >= 0)
				continue;
			int u = triangles_[t0].v[(e0 + 1) % 3];
			int v = triangles_[t0].v[(e0 + 2) % 3];
			for (int t1 = t0 + 1; t1 < triangle_count(); ++t1)
			{
				int e1 = triangles_[t1].find_edge(v, u);
				if (e1 < 0)
					continue;
				link(t0, e0, t1, e1);
				break;
			}
			assert(triangles_[t0].n[e0] >= 0);
		}

	hint_ = 0;
	return pi;
}

// True if triangle t is in conflict with p: a finite triangle contains p in its
// circumcircle, and an infinite triangle (-1, b, a) sees p strictly outside
// hull edge a->b, or p lies on that open hull edge and must split it.
bool Delaunay2D::conflicts(int t, Vec2i p) const
{
	Triangle const &tr = triangles_[t];
	if (tr.v[0] < 0)
	{
		Vec2i a = vertices_[tr.v[2]];
		Vec2i b = vertices_[tr.v[1]];
		return orient2d(a, b, p) < 0 || on_open_segment(a, b, p);
	}
	return incircle(vertices_[tr.v[0]], vertices_[tr.v[1]], vertices_[tr.v[2]],
	                p) > 0;
}

// Collect the connected cavity of triangles in conflict with p. Search starts
// at seed and walks neighbour links only.
void Delaunay2D::collect_bad(int seed, Vec2i p, util::vector<int> &bad,
                             util::bit_vector &in_bad) const
{
	util::bit_vector seen(triangle_count());
	util::vector<int> stack;
	auto push = [&](int t) {
		if (!seen[t])
		{
			seen[t] = true;
			stack.push_back(t);
		}
	};
	push(seed);
	if (!conflicts(seed, p))
		for (int e = 0; e < 3; ++e)
			push(triangles_[seed].n[e]);

	while (!stack.empty())
	{
		int t = stack.back();
		stack.pop_back();
		if (!conflicts(t, p))
			continue;
		if (!in_bad[t])
		{
			in_bad[t] = true;
			bad.push_back(t);
		}
		for (int e = 0; e < 3; ++e)
			push(triangles_[t].n[e]);
	}
}

// True if neighbour slot e of triangle t lies on the cavity boundary.
bool Delaunay2D::is_boundary(int t, int e, util::bit_vector const &in_bad) const
{
	return in_bad[t] && !in_bad[triangles_[t].n[e]];
}

// Collect cavity-boundary edges incident to v by rotating around that vertex.
// The rotation is a full cycle, including the link through infinity when v is
// on the hull.
void Delaunay2D::boundary_neighbors(int v, int t_hint,
                                    util::bit_vector const &in_bad,
                                    util::vector<BoundEdge> &out) const
{
	out.clear();
	assert(triangles_[t_hint].find_vertex(v) >= 0);

	int t = t_hint;
	int guard = 0;
	do
	{
		if (in_bad[t])
		{
			int i = triangles_[t].find_vertex(v);
			assert(i >= 0);
			int next = triangles_[t].v[(i + 1) % 3];
			int prev = triangles_[t].v[(i + 2) % 3];
			int outgoing = (i + 2) % 3;
			if (is_boundary(t, outgoing, in_bad))
			{
				BoundEdge edge;
				edge.u = v;
				edge.v = next;
				edge.nbr = triangles_[t].n[outgoing];
				edge.tri = t;
				out.push_back(edge);
			}
			int incoming = (i + 1) % 3;
			if (is_boundary(t, incoming, in_bad))
			{
				BoundEdge edge;
				edge.u = prev;
				edge.v = v;
				edge.nbr = triangles_[t].n[incoming];
				edge.tri = t;
				out.push_back(edge);
			}
		}
		int i = triangles_[t].find_vertex(v);
		assert(i >= 0);
		t = triangles_[t].n[(i + 2) % 3];
		++guard;
		assert(guard <= triangle_count() + 1);
	} while (t != t_hint);
}

// Walk the cavity boundary as a single cycle. The cycle may pass through the
// infinity vertex when the insertion lies outside the current hull.
void Delaunay2D::extract_boundary(util::bit_vector const &in_bad,
                                  util::vector<int> const &bad,
                                  util::vector<BoundEdge> &chain) const
{
	chain.clear();
	util::vector<BoundEdge> nbrs;

	int start_t = -1;
	int start_e = -1;
	for (int t : bad)
		for (int e = 0; e < 3 && start_t < 0; ++e)
			if (is_boundary(t, e, in_bad))
			{
				start_t = t;
				start_e = e;
			}
	assert(start_t >= 0);

	int start = triangles_[start_t].v[(start_e + 1) % 3];
	int prev = -2;
	int cur = start;
	int hint = start_t;
	do
	{
		boundary_neighbors(cur, hint, in_bad, nbrs);
		assert(!nbrs.empty());
		BoundEdge step = nbrs[0];
		int next = step.u == cur ? step.v : step.u;
		if (nbrs.size() > 1 && next == prev)
		{
			step = nbrs[1];
			next = step.u == cur ? step.v : step.u;
		}
		assert(next != prev);
		chain.push_back(step);
		prev = cur;
		cur = next;
		hint = step.tri;
	} while (cur != start);
}

// Delete cavity triangles by compacting the survivors and remapping links.
void Delaunay2D::compact_bad(util::bit_vector const &in_bad,
                             util::vector<BoundEdge> &chain)
{
	util::vector<int> remap(triangle_count(), -1);
	util::vector<Triangle> kept;
	kept.reserve(triangle_count());
	for (int t = 0; t < triangle_count(); ++t)
		if (!in_bad[t])
		{
			remap[t] = (int)kept.size();
			kept.push_back(triangles_[t]);
		}
	for (Triangle &tr : kept)
		for (int e = 0; e < 3; ++e)
			tr.n[e] = remap[tr.n[e]];
	for (BoundEdge &edge : chain)
		edge.nbr = remap[edge.nbr];
	triangles_.swap(kept);
	if (hint_ >= 0)
		hint_ = hint_ < (int)remap.size() ? remap[hint_] : -1;
	if (hint_ < 0 && !triangles_.empty())
		hint_ = 0;
}

// Create one triangle from each cavity-boundary edge to p and restore links.
// Boundary edges incident to infinity become new infinite triangles.
void Delaunay2D::retriangulate(int pi, util::vector<BoundEdge> const &chain)
{
	Vec2i p = vertices_[pi];
	util::vector<int> created;
	for (BoundEdge const &edge : chain)
	{
		Triangle tr{};
		if (edge.u < 0)
		{
			tr.v[0] = -1;
			tr.v[1] = edge.v;
			tr.v[2] = pi;
		}
		else if (edge.v < 0)
		{
			tr.v[0] = -1;
			tr.v[1] = pi;
			tr.v[2] = edge.u;
		}
		else
		{
			int o = orient2d(vertices_[edge.u], vertices_[edge.v], p);
			if (o == 0)
				continue;
			if (o > 0)
			{
				tr.v[0] = edge.u;
				tr.v[1] = edge.v;
				tr.v[2] = pi;
			}
			else
			{
				tr.v[0] = edge.u;
				tr.v[1] = pi;
				tr.v[2] = edge.v;
			}
		}
		tr.n[0] = tr.n[1] = tr.n[2] = -1;
		int tid = triangle_count();
		triangles_.push_back(tr);
		created.push_back(tid);
		int e = triangles_[tid].find_edge(edge.u, edge.v);
		int ne = triangles_[edge.nbr].find_edge(edge.u, edge.v);
		assert(e >= 0 && ne >= 0);
		link(tid, e, edge.nbr, ne);
	}

	for (int i = 0; i < (int)created.size(); ++i)
		for (int j = i + 1; j < (int)created.size(); ++j)
		{
			int t0 = created[i];
			int t1 = created[j];
			int shared = -2;
			for (int a = 0; a < 3; ++a)
				for (int b = 0; b < 3; ++b)
					if (triangles_[t0].v[a] == triangles_[t1].v[b] &&
					    triangles_[t0].v[a] != pi)
						shared = triangles_[t0].v[a];
			if (shared == -2)
				continue;
			int e0 = triangles_[t0].find_edge(shared, pi);
			int e1 = triangles_[t1].find_edge(shared, pi);
			if (e0 >= 0 && e1 >= 0 && triangles_[t0].n[e0] < 0 &&
			    triangles_[t1].n[e1] < 0)
				link(t0, e0, t1, e1);
		}

	if (!created.empty())
		hint_ = created.back();
}

int Delaunay2D::insert(Vec2i p)
{
	assert(coord_in_range(p));

	if (triangles_.empty())
		return insert_flat(p);

	int t = locate(p);
	Triangle const &tr = triangles_[t];
	for (int k = 0; k < 3; ++k)
		if (tr.v[k] >= 0 && vertices_[tr.v[k]] == p)
			return tr.v[k];

	int pi = vertex_count();
	vertices_.push_back(p);
	hint_ = t;

	util::vector<int> bad;
	util::bit_vector in_bad(triangle_count());
	collect_bad(t, p, bad, in_bad);
	assert(!bad.empty());

	util::vector<BoundEdge> chain;
	extract_boundary(in_bad, bad, chain);
	compact_bad(in_bad, chain);
	retriangulate(pi, chain);
	return pi;
}

} // namespace util
