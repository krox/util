#include "util/threadpool.h"
#include "catch2/catch_test_macros.hpp"
#include "fmt/format.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <numeric>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <type_traits>

using namespace std::chrono_literals;

TEST_CASE("threadpool")
{
	SECTION("async")
	{
		util::ThreadPool pool{2};
		auto f = [](int x) {
			std::this_thread::sleep_for(20ms);
			return 2 * x;
		};
		auto e = pool.async([]() { throw std::runtime_error("foo"); });
		auto a = pool.async(f, 1);
		auto b = pool.async(f, 2);
		auto c = pool.async(f, 3);
		static_assert(std::is_same_v<decltype(a), util::Task<int>>);
		CHECK(a.get() == 2);
		CHECK(b.get() == 4);
		CHECK(c.get() == 6);
		REQUIRE_THROWS(e.get());

		auto g = pool.async([x = std::make_unique<int>(42)]() { return *x; });
		CHECK(g.get() == 42);
	}
}

TEST_CASE("fabric")
{
	SECTION("num_threads resolves -1 to hardware_concurrency")
	{
		util::Fabric fabric;
		int hw = (int)std::thread::hardware_concurrency();
		CHECK(fabric.num_threads() == hw);
		CHECK(fabric.num_threads() >= 0);

		fabric.set_num_threads(3);
		CHECK(fabric.num_threads() == 3);
		fabric.set_num_threads(0);
		CHECK(fabric.num_threads() == 0);
		fabric.set_num_threads(-1);
		CHECK(fabric.num_threads() == hw);
	}

	SECTION("call operator collects ordered results")
	{
		util::Fabric fabric{4};

		auto results = fabric([](int worker_id, int num_threads) {
			CHECK(num_threads == 4);
			return worker_id * worker_id;
		});

		CHECK(results == std::vector<int>{0, 1, 4, 9});
	}

	SECTION("call operator waits for all workers before rethrowing")
	{
		util::Fabric fabric{2};
		std::promise<void> thrower_started;
		std::promise<void> blocker_started;
		std::promise<void> release_thrower;
		std::promise<void> release_blocker;
		auto release_thrower_future = release_thrower.get_future().share();
		auto release_blocker_future = release_blocker.get_future().share();
		std::atomic<bool> blocker_finished = false;

		auto call = std::async(std::launch::async, [&] {
			REQUIRE_THROWS_AS(fabric([&](int worker_id, int num_threads) {
				                  REQUIRE(num_threads == 2);
				                  if (worker_id == 0)
				                  {
					                  thrower_started.set_value();
					                  release_thrower_future.wait();
					                  throw std::runtime_error("foo");
				                  }

				                  blocker_started.set_value();
				                  release_blocker_future.wait();
				                  blocker_finished.store(true);
			                  }),
			                  std::runtime_error);
		});

		thrower_started.get_future().wait();
		blocker_started.get_future().wait();
		release_thrower.set_value();

		CHECK(call.wait_for(20ms) == std::future_status::timeout);
		CHECK_FALSE(blocker_finished.load());

		release_blocker.set_value();
		call.get();
		CHECK(blocker_finished.load());
	}

	SECTION("zero workers run on the caller")
	{
		util::Fabric fabric{0};
		CHECK(fabric.num_threads() == 0);
		auto caller = std::this_thread::get_id();

		auto results = fabric([&](int worker_id, int num_threads) {
			CHECK(worker_id == 0);
			CHECK(num_threads == 1);
			CHECK(std::this_thread::get_id() == caller);
			return worker_id + num_threads;
		});

		CHECK(results == std::vector<int>{1});
	}

	SECTION("workers are created lazily and reused until the count changes")
	{
		std::atomic<int> started{0};
		std::atomic<int> alive{0};

		// Armed once per worker thread. The destructor runs when that thread
		// exits, which join waits for.
		struct Tls
		{
			std::atomic<int> *alive = nullptr;
			bool armed = false;

			void arm(std::atomic<int> *alive_counter,
			         std::atomic<int> *started_counter)
			{
				if (armed)
					return;
				armed = true;
				alive = alive_counter;
				alive->fetch_add(1, std::memory_order_relaxed);
				started_counter->fetch_add(1, std::memory_order_relaxed);
			}

			~Tls()
			{
				if (alive)
					alive->fetch_sub(1, std::memory_order_relaxed);
			}
		};

		std::vector<std::thread::id> ids(4);
		auto work = [&](int i, int) {
			thread_local Tls tls;
			tls.arm(&alive, &started);
			ids[(size_t)i] = std::this_thread::get_id();
		};

		util::Fabric fabric;
		fabric.set_num_threads(4);
		CHECK(started.load() == 0);

		fabric(work);
		CHECK(started.load() == 4);
		CHECK(alive.load() == 4);
		auto first = ids;
		for (auto id : first)
			CHECK(id != std::this_thread::get_id());

		fabric(work);
		CHECK(started.load() == 4);
		CHECK(alive.load() == 4);
		CHECK(ids == first);

		fabric.set_num_threads(2);
		CHECK(started.load() == 4);
		fabric(work);
		CHECK(started.load() == 6);
		CHECK(alive.load() == 2);

		fabric.set_num_threads(0);
		CHECK(fabric.num_threads() == 0);
		fabric([](int, int) {});
		CHECK(alive.load() == 0);
		CHECK(started.load() == 6);
	}

	SECTION("each worker gets its own copy of the callable")
	{
		struct Sighting
		{
			void *self = nullptr;
			int hits = 0;
		};

		struct Functor
		{
			std::shared_ptr<std::atomic<int>> copies =
			    std::make_shared<std::atomic<int>>(0);
			std::shared_ptr<std::mutex> mu = std::make_shared<std::mutex>();
			std::shared_ptr<std::vector<Sighting>> seen =
			    std::make_shared<std::vector<Sighting>>();
			int hits = 0;

			Functor() = default;
			Functor(Functor const &other)
			    : copies(other.copies), mu(other.mu), seen(other.seen),
			      hits(other.hits)
			{
				copies->fetch_add(1, std::memory_order_relaxed);
			}
			Functor(Functor &&other) noexcept
			    : copies(std::move(other.copies)), mu(std::move(other.mu)),
			      seen(std::move(other.seen)), hits(other.hits)
			{}
			Functor &operator=(Functor const &) = delete;
			Functor &operator=(Functor &&) = delete;

			void operator()(int, int)
			{
				++hits;
				std::lock_guard lock(*mu);
				seen->push_back(Sighting{this, hits});
			}
		};

		util::Fabric fabric{4};
		Functor functor;
		fabric(functor);

		CHECK(functor.copies->load() == 4);
		CHECK(functor.hits == 0);
		REQUIRE(functor.seen->size() == 4);

		std::vector<void *> selves;
		for (auto const &sighting : *functor.seen)
		{
			CHECK(sighting.hits == 1);
			CHECK(sighting.self != &functor);
			selves.push_back(sighting.self);
		}
		std::sort(selves.begin(), selves.end());
		CHECK(std::unique(selves.begin(), selves.end()) == selves.end());
	}

	SECTION("parallel_for_each free function")
	{
		std::vector<int> v = {1, 2, 3, 4, 5};

		util::Fabric fabric{4};
		util::bulk_options options;
		options.chunk_size = 2;

		util::parallel_for_each(fabric, v, [](int &x) { x *= 3; }, options);
		CHECK(v == std::vector{3, 6, 9, 12, 15});
	}

	SECTION("parallel_for_each free function with worker-local state")
	{
		std::vector<int> v(10'000);
		for (int i = 0; i < (int)v.size(); ++i)
			v[(size_t)i] = i;

		util::Fabric fabric{4};
		util::bulk_options options;
		options.chunk_size = 113;
		std::atomic<int> state_count{0};
		std::atomic<int> sum{0};
		std::mutex states_mutex;
		std::vector<std::shared_ptr<std::atomic<int>>> states;

		util::parallel_for_each(
		    fabric, v,
		    [&]() {
			    auto state = std::make_shared<std::atomic<int>>(0);
			    state_count.fetch_add(1);
			    std::lock_guard lock(states_mutex);
			    states.push_back(state);
			    return state;
		    },
		    [&sum](auto &state, int x) {
			    state->fetch_add(1);
			    sum += x;
		    },
		    options);

		CHECK(state_count <= fabric.num_threads());
		REQUIRE(!states.empty());

		int total_uses = 0;
		bool saw_reuse = false;
		for (auto const &state : states)
		{
			int uses = state->load();
			total_uses += uses;
			saw_reuse = saw_reuse || uses > 1;
		}

		CHECK(total_uses == (int)v.size());
		CHECK(saw_reuse);
		CHECK(sum == 49'995'000);
	}

	SECTION("parallel for_each free function with worker-local state "
	        "propagates exceptions")
	{
		std::vector<int> v(128);
		for (int i = 0; i < (int)v.size(); ++i)
			v[(size_t)i] = i;

		util::Fabric fabric{4};
		util::bulk_options options;
		options.chunk_size = 9;

		REQUIRE_THROWS_AS(util::parallel_for_each(
		                      fabric, v, [] { return 0; },
		                      [](int &, int x) {
			                      if (x == 42)
				                      throw std::runtime_error("foo");
		                      },
		                      options),
		                  std::runtime_error);
	}

	SECTION("parallel for_each free function with worker-local state supports "
	        "chunking")
	{
		std::vector<int> v(257, 0);
		util::Fabric fabric{4};
		util::bulk_options options;
		options.chunk_size = 17;
		std::atomic<int> state_count{0};

		util::parallel_for_each(
		    fabric, v,
		    [&] {
			    state_count.fetch_add(1);
			    return 0;
		    },
		    [](int &state, int &x) {
			    ++state;
			    x += 1;
		    },
		    options);

		CHECK(state_count <= fabric.num_threads());
		CHECK(v == std::vector<int>(257, 1));
	}

	SECTION("parallel filter unordered free function")
	{
		std::vector<int> v = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9};

		util::Fabric fabric{4};
		util::bulk_options options;
		options.chunk_size = 2;

		auto r = util::parallel_filter_unordered(
		    fabric, v, [](int x) -> bool { return x % 2 == 1; }, options);

		std::sort(r.begin(), r.end());
		CHECK(r == std::vector<int>{1, 3, 5, 7, 9});
	}

	SECTION("parallel filter unordered free function with worker-local state")
	{
		std::vector<int> v(10'000);
		for (int i = 0; i < (int)v.size(); ++i)
			v[(size_t)i] = i;

		util::Fabric fabric{4};
		util::bulk_options options;
		options.chunk_size = 113;
		std::atomic<int> state_count{0};
		std::mutex states_mutex;
		std::vector<std::shared_ptr<std::atomic<int>>> states;

		auto r = util::parallel_filter_unordered(
		    fabric, v,
		    [&]() {
			    auto state = std::make_shared<std::atomic<int>>(0);
			    state_count.fetch_add(1);
			    std::lock_guard lock(states_mutex);
			    states.push_back(state);
			    return state;
		    },
		    [](auto &state, int x) -> bool {
			    state->fetch_add(1);
			    return x % 2 == 1;
		    },
		    options);

		std::sort(r.begin(), r.end());
		CHECK(r.size() == v.size() / 2);
		CHECK(r.front() == 1);
		CHECK(r.back() == 9'999);
		CHECK(state_count <= fabric.num_threads());
		REQUIRE(!states.empty());

		int total_uses = 0;
		bool saw_reuse = false;
		for (auto const &state : states)
		{
			int uses = state->load();
			total_uses += uses;
			saw_reuse = saw_reuse || uses > 1;
		}

		CHECK(total_uses == (int)v.size());
		CHECK(saw_reuse);
	}

	SECTION("parallel helpers destroy scratch on worker threads")
	{
		struct Scratch
		{
			std::thread::id owner{};
			std::atomic<int> *destroyed = nullptr;
			std::atomic<int> *destroyed_on_owner = nullptr;
			int processed = 0;

			Scratch() = default;
			Scratch(Scratch const &) = delete;
			Scratch &operator=(Scratch const &) = delete;
			Scratch(Scratch &&other) noexcept
			    : owner(other.owner), destroyed(other.destroyed),
			      destroyed_on_owner(other.destroyed_on_owner),
			      processed(other.processed)
			{
				other.owner = {};
				other.destroyed = nullptr;
				other.destroyed_on_owner = nullptr;
				other.processed = 0;
			}
			Scratch &operator=(Scratch &&other) noexcept
			{
				if (this == &other)
					return *this;
				owner = other.owner;
				destroyed = other.destroyed;
				destroyed_on_owner = other.destroyed_on_owner;
				processed = other.processed;
				other.owner = {};
				other.destroyed = nullptr;
				other.destroyed_on_owner = nullptr;
				other.processed = 0;
				return *this;
			}
			~Scratch()
			{
				if (!destroyed)
					return;
				destroyed->fetch_add(1);
				if (owner != std::thread::id{} &&
				    std::this_thread::get_id() == owner)
					destroyed_on_owner->fetch_add(1);
			}
		};

		util::Fabric fabric{4};
		std::atomic<int> state_count{0};
		std::atomic<int> destroyed{0};
		std::atomic<int> destroyed_on_owner{0};
		util::bulk_options options;
		options.chunk_size = 17;
		std::vector<int> v(257, 0);

		util::parallel_for_each(
		    fabric, v,
		    [&] {
			    Scratch state;
			    state.destroyed = &destroyed;
			    state.destroyed_on_owner = &destroyed_on_owner;
			    state_count.fetch_add(1);
			    return state;
		    },
		    [](Scratch &state, int &) {
			    state.owner = std::this_thread::get_id();
			    state.processed += 1;
		    },
		    options);

		CHECK(std::accumulate(v.begin(), v.end(), 0) == 0);
		CHECK(destroyed.load() == state_count.load());
		CHECK(destroyed_on_owner.load() == destroyed.load());
	}
}
