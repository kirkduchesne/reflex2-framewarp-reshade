#pragma once
#include <random>
#include <vector>

// The search by halves against a walk back from the newest, one report at a time.
static void test_aim_search()
{
	std::mt19937_64 random(7);
	uint64_t cases = 0;
	for (int round = 0; round < 400; round++)
	{
		const uint64_t size = 1 + random() % 700, most = 1 + random() % 600;
		std::vector<uint64_t> us(size);
		uint64_t at = random() % 1000;
		// (Some come at the same microsecond, and some after a pause.)
		for (uint64_t &one : us)
			one = at += random() % 5 == 0 ? 0 : random() % 97 == 0 ? 50000 : random() % 250;
		for (int n = 0; n < 200; n++)
		{
			const uint64_t newest = random() % size, floor = random() % (newest + 1);
			const uint64_t aim = n % 4 == 0 ? us[random() % size] : n % 50 == 1 ? 0 : random() % (us.back() + 500);
			uint64_t report = newest;
			for (uint64_t steps = 0; report > floor && steps < most && us[report] > aim; steps++)
				report--;
			assert(aim_search::newest_by(newest, floor, most, aim, [&](uint64_t i) { return us[i]; }) == report);
			cases++;
		}
	}
	printf("PASS %llu input-delay lookups match a walk through the reports\n", static_cast<unsigned long long>(cases));
}
