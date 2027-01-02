#pragma once

#include "util/bit_vector.h"
#include "util/linalg.h"
#include "util/vector.h"
#include <array>
#include <cstdint>
#include <span>

namespace util {

// base type for exact 2D geometry based on integer coordinates
// NOTE: algorithms may support less than full int32_t range
using Vec2i = Vector<int32_t, 2>;

// Orientation of the ordered triple (a, b, c).
//   +1  counter-clockwise orientation
//   -1  clockwise orientation
//    0  a, b, c are collinear
int orient2d(Vec2i a, Vec2i b, Vec2i c);

// In-circle test for a triangle (a, b, c).
//   +1  d is strictly inside the circumcircle
//   -1  d is strictly outside the circumcircle
//    0  a, b, c, d are cocircular
// Precondition: orient2d(a, b, c) > 0, and every coordinate has absolute
// value at most 2^29.
int incircle(Vec2i a, Vec2i b, Vec2i c, Vec2i d);

// Incremental 2D Delaunay triangulation of integer points.
// Implementation notes:
// - Starts empty, then each .insert() adds one point with the Bowyer-Watson
//   algorithm. I.e.: remove existing triangles that contain the new point in
//   their circumcircle, then add new triangles around the new point to fill the
//   cavity again.
// - The boundary is handled by having one virtual vertex "at infinity" with
//   vertex index -1, and an "outside" triangle for each edge on the convex
//   hull.
// - Current implementation is O(n^2) in the worst case. Could be improved to
//   O(n log n) by using a proper search structure to find triangles close to a
//   new point.
class Delaunay2D
{
  public:
	struct Triangle
	{
		int v[3]; // CCW vertex indices; v[0] == -1 iff the triangle is infinite
		int n[3]; // neighbour opposite vertex i, across edge v[i+1]->v[i+2]

		int find_vertex(int vertex) const
		{
			for (int i = 0; i < 3; ++i)
				if (v[i] == vertex)
					return i;
			return -1;
		}

		// Neighbour slot opposite the undirected edge (u, w), or -1.
		int find_edge(int u, int w) const
		{
			int i = find_vertex(u);
			int j = find_vertex(w);
			if (i < 0 || j < 0 || i == j)
				return -1;
			return 3 - i - j;
		}
	};

  private:
	util::vector<Vec2i> vertices_;
	util::vector<Triangle> triangles_;
	int hint_ = -1;

	struct BoundEdge
	{
		int u = -1;
		int v = -1;
		int nbr = -1;
		int tri = -1;
	};

	void link(int t0, int e0, int t1, int e1);
	int locate(Vec2i p) const;
	int insert_flat(Vec2i p);
	bool conflicts(int t, Vec2i p) const;
	void collect_bad(int seed, Vec2i p, util::vector<int> &bad,
	                 util::bit_vector &in_bad) const;
	bool is_boundary(int t, int e, util::bit_vector const &in_bad) const;
	void boundary_neighbors(int v, int t_hint, util::bit_vector const &in_bad,
	                        util::vector<BoundEdge> &out) const;
	void extract_boundary(util::bit_vector const &in_bad,
	                      util::vector<int> const &bad,
	                      util::vector<BoundEdge> &chain) const;
	void compact_bad(util::bit_vector const &in_bad,
	                 util::vector<BoundEdge> &chain);
	void retriangulate(int pi, util::vector<BoundEdge> const &chain);

  public:
	Delaunay2D() = default;

	void clear();

	// Insert p and return its vertex index
	// Duplicate coordinates are ignored and the existing index is returned
	// Coordinates must satisfy |x|,|y| <= 2^29.
	int insert(Vec2i p);

	int vertex_count() const noexcept { return (int)vertices_.size(); }
	int triangle_count() const noexcept { return (int)triangles_.size(); }

	// vertices in insertion order (without duplicates)
	std::span<const Vec2i> vertices() const noexcept { return vertices_; }
	Vec2i vertex(int i) const { return vertices_[i]; }

	// Vertex indices of triangle i. Infinite triangles have v[0] == -1.
	std::array<int, 3> triangle(int i) const
	{
		return {triangles_[i].v[0], triangles_[i].v[1], triangles_[i].v[2]};
	}

	// Neighbour opposite vertex i, across edge v[i+1]->v[i+2].
	std::array<int, 3> neighbors(int i) const
	{
		return {triangles_[i].n[0], triangles_[i].n[1], triangles_[i].n[2]};
	}

	Triangle const &triangle_ref(int i) const { return triangles_[i]; }
};

} // namespace util
