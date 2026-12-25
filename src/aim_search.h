#pragma once
#include <cstdint>

// The report an aim goes by, out of a ring of reports in the order they came.
namespace aim_search
{
// The newest report, of `newest` and the `most` before it, that had come by `aim_us` (`at` gives when each came).
// None older than `floor`: that one if none newer had come by then. The times never go down from one report to the
// next, so it is searched for by halves: an 8000 Hz mouse sends 400 reports in 50 ms, and the card stands still
// while its warp's aim is looked up.
template <class At>
uint64_t newest_by(uint64_t newest, uint64_t floor, uint64_t most, uint64_t aim_us, At at)
{
	if (newest <= floor || at(newest) <= aim_us)
		return newest;
	uint64_t low = newest > most && newest - most > floor ? newest - most : floor, high = newest;
	// (`high` had not come by then; `low` had, or is the oldest there is to take.)
	while (high - low > 1)
	{
		const uint64_t middle = low + (high - low) / 2;
		(at(middle) <= aim_us ? low : high) = middle;
	}
	return low;
}
}
