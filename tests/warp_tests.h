// The add-on's whole work at a present, on D3D12 WARP: both command lists, the gate, the watching thread and the HUD
// laid on last. Only NVIDIA's runtime is stood in for, by a pass that moves the picture a pixel to the side, leaves
// what the mask marks, and writes the cameras the card read into the last row.
#include <random>
static const UINT SIDE = 16;
static std::vector<ComPtr<ID3D12DescriptorHeap>> test_heaps;
static bool test_evaluate(ID3D12GraphicsCommandList *list, const WarpInputs &in)
{
	static const char source[] =
		"Texture2D<float4> colour : register(t0);\n"
		"Texture2D<float> mask : register(t1);\n"
		"RWTexture2D<float4> result : register(u0);\n"
		"cbuffer cameras : register(b0) { float4 rows[8]; };\n"
		"[numthreads(8, 8, 1)]\n"
		"void main(uint3 id : SV_DispatchThreadID)\n"
		"{\n"
		"	uint2 from = mask[id.xy] > 0.0 ? id.xy : uint2(min(id.x + 1, 15), id.y);\n"
		"	result[id.xy] = id.y == 15 ? float4(saturate(abs(rows[id.x / 4][id.x % 4])).xxx, 1.0) : colour[from];\n"
		"}\n";
	static ComPtr<ID3D12RootSignature> signature;
	static ComPtr<ID3D12PipelineState> pipeline;
	if (!pipeline)
	{
		ComPtr<ID3DBlob> code, blob, errors;
		assert(SUCCEEDED(D3DCompile(source, sizeof(source) - 1, "stand-in", nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, &errors)));
		D3D12_DESCRIPTOR_RANGE ranges[2] = {{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 2, 0, 0, 0}, {D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 1, 0, 0, 2}};
		D3D12_ROOT_PARAMETER parameters[2] = {};
		parameters[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
		parameters[0].DescriptorTable = {2, ranges};
		parameters[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
		D3D12_ROOT_SIGNATURE_DESC desc = {2, parameters, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
		assert(SUCCEEDED(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors)));
		assert(SUCCEEDED(g_device->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(&signature))));
		D3D12_COMPUTE_PIPELINE_STATE_DESC state = {};
		state.pRootSignature = signature.Get();
		state.CS = {code->GetBufferPointer(), code->GetBufferSize()};
		assert(SUCCEEDED(g_device->CreateComputePipelineState(&state, IID_PPV_ARGS(&pipeline))));
	}
	D3D12_DESCRIPTOR_HEAP_DESC heap = {D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 3, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
	ComPtr<ID3D12DescriptorHeap> views;
	assert(SUCCEEDED(g_device->CreateDescriptorHeap(&heap, IID_PPV_ARGS(&views))));
	const UINT step = g_device->GetDescriptorHandleIncrementSize(heap.Type);
	auto at = views->GetCPUDescriptorHandleForHeapStart();
	g_device->CreateShaderResourceView(in.colour, nullptr, at);
	at.ptr += step;
	D3D12_SHADER_RESOURCE_VIEW_DESC none = {};
	none.Format = DXGI_FORMAT_R8_UNORM;
	none.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
	none.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
	none.Texture2D.MipLevels = 1;
	g_device->CreateShaderResourceView(in.noWarpMask, in.noWarpMask ? nullptr : &none, at);
	at.ptr += step;
	g_device->CreateUnorderedAccessView(in.output, nullptr, nullptr, at);
	ID3D12DescriptorHeap *heaps[] = {views.Get()};
	list->SetDescriptorHeaps(1, heaps);
	list->SetComputeRootSignature(signature.Get());
	list->SetPipelineState(pipeline.Get());
	list->SetComputeRootDescriptorTable(0, views->GetGPUDescriptorHandleForHeapStart());
	list->SetComputeRootConstantBufferView(1, in.matrixBuffer->GetGPUVirtualAddress());
	list->Dispatch(SIDE / 8, SIDE / 8, 1);
	test_heaps.push_back(views);
	return true;
}

struct TestQueue
{
	ID3D12CommandQueue *queue;
	uint64_t get_native() const { return reinterpret_cast<uint64_t>(queue); }
};
struct TestDevice
{
	reshade::api::device_api get_api() const { return reshade::api::device_api::d3d12; }
	uint64_t get_native() const { return reinterpret_cast<uint64_t>(g_device); }
};
struct TestChain
{
	TestDevice device;
	ID3D12Resource *back;
	TestDevice *get_device() { return &device; }
	reshade::api::resource get_current_back_buffer() const { return {reinterpret_cast<uint64_t>(back)}; }
};

struct WarpBench
{
	using Pixels = std::vector<uint32_t>;
	ComPtr<ID3D12CommandQueue> queue;
	ComPtr<ID3D12CommandAllocator> alloc;
	ComPtr<ID3D12GraphicsCommandList> list;
	ComPtr<ID3D12Fence> fence;
	ComPtr<ID3D12Resource> up, down;
	UINT64 tick = 0;

	static ComPtr<ID3D12Resource> buffer(D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state)
	{
		D3D12_HEAP_PROPERTIES props = {};
		props.Type = type;
		D3D12_RESOURCE_DESC desc = {};
		desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
		desc.Width = 256 * SIDE;
		desc.Height = desc.DepthOrArraySize = desc.MipLevels = desc.SampleDesc.Count = 1;
		desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
		ComPtr<ID3D12Resource> made;
		assert(SUCCEEDED(g_device->CreateCommittedResource(&props, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(&made))));
		return made;
	}
	WarpBench()
	{
		D3D12_COMMAND_QUEUE_DESC desc = {};
		assert(SUCCEEDED(g_device->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue))));
		assert(SUCCEEDED(g_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&alloc))));
		assert(SUCCEEDED(g_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, alloc.Get(), nullptr, IID_PPV_ARGS(&list))));
		assert(SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))));
		up = buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
		down = buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
	}
	void run()
	{
		assert(SUCCEEDED(list->Close()));
		ID3D12CommandList *lists[] = {list.Get()};
		queue->ExecuteCommandLists(1, lists);
		assert(SUCCEEDED(queue->Signal(fence.Get(), ++tick)));
		assert(SUCCEEDED(fence->SetEventOnCompletion(tick, nullptr)));
		assert(SUCCEEDED(g_device->GetDeviceRemovedReason()));
		assert(SUCCEEDED(alloc->Reset()) && SUCCEEDED(list->Reset(alloc.Get(), nullptr)));
	}
	void copy(ID3D12Resource *resource, D3D12_RESOURCE_STATES state, bool in)
	{
		const auto moved = in ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_COPY_SOURCE;
		D3D12_TEXTURE_COPY_LOCATION tex = {}, buf = {};
		tex.pResource = resource;
		buf.pResource = in ? up.Get() : down.Get();
		buf.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
		buf.PlacedFootprint = {0, {resource->GetDesc().Format, SIDE, SIDE, 1, 256}};
		auto barrier = transition(resource, state, moved);
		list->ResourceBarrier(1, &barrier);
		list->CopyTextureRegion(in ? &tex : &buf, 0, 0, 0, in ? &buf : &tex, nullptr);
		barrier = transition(resource, moved, state);
		list->ResourceBarrier(1, &barrier);
		run();
	}
	// (Every format here has 4 bytes a pixel.)
	void put(ID3D12Resource *resource, const Pixels &pixels, D3D12_RESOURCE_STATES state = REST)
	{
		uint8_t *map = nullptr;
		assert(SUCCEEDED(up->Map(0, nullptr, reinterpret_cast<void **>(&map))));
		for (UINT y = 0; y < SIDE; y++)
			memcpy(map + 256 * y, pixels.data() + SIDE * y, 4 * SIDE);
		up->Unmap(0, nullptr);
		copy(resource, state, true);
	}
	Pixels get(ID3D12Resource *resource, D3D12_RESOURCE_STATES state = REST)
	{
		copy(resource, state, false);
		Pixels pixels(SIDE * SIDE);
		uint8_t *map = nullptr;
		assert(SUCCEEDED(down->Map(0, nullptr, reinterpret_cast<void **>(&map))));
		for (UINT y = 0; y < SIDE; y++)
			memcpy(pixels.data() + SIDE * y, map + 256 * y, 4 * SIDE);
		down->Unmap(0, nullptr);
		return pixels;
	}
};

static void test_warp()
{
	InitializeCriticalSection(&g_late_lock);
	InitializeCriticalSection(&g_trace_lock);
	g_game_device = g_device;
	ComPtr<ID3D12InfoQueue> told;
	g_device->QueryInterface(IID_PPV_ARGS(&told));
	if (told)
	{
		told->ClearStoredMessages();
		told->SetMessageCountLimit(-1);
	}
	WarpBench bench;
	std::mt19937 random(11);
	const auto noise = [&] {
		WarpBench::Pixels pixels(SIDE * SIDE);
		for (auto &one : pixels)
			one = random();
		return pixels;
	};
	const auto format = DXGI_FORMAT_R8G8B8A8_UNORM;
	auto back = texture(format, SIDE, SIDE, D3D12_RESOURCE_FLAG_NONE);
	auto layer = texture(format, SIDE, SIDE, D3D12_RESOURCE_FLAG_NONE), scene = texture(format, SIDE, SIDE, D3D12_RESOURCE_FLAG_NONE);
	auto barrier = transition(back.Get(), REST, D3D12_RESOURCE_STATE_PRESENT);
	bench.list->ResourceBarrier(1, &barrier);
	bench.run();
	bench.put(layer.Get(), noise());
	bench.put(scene.Get(), noise());

	const uint32_t index = 77;
	const auto fill_depth = [&](uint32_t held) {
		WarpBench::Pixels depth(SIDE * SIDE);
		for (UINT i = 0; i < SIDE * SIDE; i++)
		{
			const float d = i % 5 == held ? 0.5f : 0.01f;
			memcpy(&depth[i], &d, 4);
		}
		bench.put(g_depth[0].Get(), depth);
	};
	g_depth[0] = texture(DXGI_FORMAT_R32_FLOAT, SIDE, SIDE, D3D12_RESOURCE_FLAG_NONE);
	fill_depth(1);
	Frame &frame = g_frames[index & 63];
	frame = Frame{};
	frame.index = index;
	frame.has_camera = frame.has_mouse = frame.depth_inverted = true;
	frame.axes = {{1, 0, 0}, {0, 0, 1}, {0, 1, 0}};
	frame.view_to_clip[0] = 1;
	frame.view_to_clip[5] = 1.7f;
	frame.view_to_clip[11] = 1;
	frame.view_to_clip[14] = .1f;
	frame.depth = 0;
	frame.depth_size[0] = frame.depth_size[1] = SIDE;
	frame.depth_copy = 1;
	frame.lead[0] = .02;
	frame.simulated_us = now_us();
	g_stick_on = false;
	g_move = false;
	g_gun_metres = .75f;
	g_presenting = index;
	TestQueue queue{bench.queue.Get()};
	TestChain chain{{}, back.Get()};
	const auto present = [&] {
		g_hud_laid = false;
		const uint64_t before = g_sent;
		warp_at_present(&queue, &chain, spaced_2x::Picture{});
		assert(g_sent == before + 3);
		hud_last(&queue, &chain);
	};
	const auto drawn = [&] {
		auto pixels = bench.get(back.Get(), D3D12_RESOURCE_STATE_PRESENT);
		assert(g_fence->GetCompletedValue() == g_sent);
		return pixels;
	};

	// The HUD laid on in the warp's list, against its own list after the warp (as while a burst is recorded: the
	// pictures here are too small to be). The second present of each pair takes the first one's mask.
	g_scenes[index & 3] = {index, scene, layer, true};
	uint64_t reused = 0;
	for (float smear : {0.f, 1.f})
		for (uint32_t held : {1u, 3u})
		{
			g_smear = smear;
			fill_depth(held);
			frame.depth_copy++;
			const auto picture = noise();
			WarpBench::Pixels shown[2];
			for (int with : {0, 1})
			{
				bench.put(back.Get(), picture, D3D12_RESOURCE_STATE_PRESENT);
				g_burst_state = with ? 0 : 1;
				g_bare_laid = g_bare_laid_with = g_bare_missed = 0;
				present();
				assert(g_bare_laid.load() == 1 && g_bare_laid_with.load() == uint64_t(with) && g_bare_missed.load() == 0);
				shown[with] = drawn();
				assert(g_masks_reused.load() == reused + with);
			}
			reused++;
			assert(shown[0] == shown[1] && shown[0] != picture);
		}
	g_burst_state = 0;
	g_smear = 0;
	puts("PASS HUD laid on in the warp's list, edge blur on and off: same pixels as on its own list");

	// Without the HUD step: every pixel, with the mask of each depth in turn.
	g_scenes[index & 3] = {};
	for (uint32_t held : {2u, 2u, 4u})
	{
		static uint32_t last = 0;
		if (held != last)
		{
			fill_depth(held);
			frame.depth_copy++;
		}
		const bool same = held == last;
		last = held;
		const uint64_t before = g_masks_reused.load();
		const auto picture = noise();
		bench.put(back.Get(), picture, D3D12_RESOURCE_STATE_PRESENT);
		present();
		const auto shown = drawn();
		assert(g_masks_reused.load() == before + (same ? 1 : 0));
		for (UINT i = 0; i < SIDE * (SIDE - 1); i++)
			assert(shown[i] == picture[i % 5 == held || i % SIDE == SIDE - 1 ? i : i + 1]);
	}
	puts("PASS first-person mask reused for the same depth copy and filled again for a new one");

	// A mouse report that comes after the present has returned, while the card is still at the game's frame: the
	// card must read the cameras aimed by it.
	for (int i = 0; i < 2; i++)
	{
		g_axis[i].known = true;
		g_axis[i].trust = TRUST_MOST;
		g_axis[i].per_count = .001;
	}
	g_input_delay_ms = 0;
	g_arrived[1] = g_arrived[2] = Arrived{};
	g_arrived[1].us = g_arrived[2].us = now_us();
	g_arrived[2].sum_x = 150;
	g_arrived_count = 1;
	g_taken = true;
	frame.taken = true;
	frame.game_took = 1;
	ComPtr<ID3D12Fence> hold;
	assert(SUCCEEDED(g_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&hold))));
	bench.queue->Wait(hold.Get(), 1);
	Own &own = g_own[g_warps % 4];
	present();
	float early[32], late[32];
	memcpy(early, own.map, sizeof(early));
	g_arrived_count = 2;
	assert(SUCCEEDED(hold->Signal(1)));
	const auto shown = drawn();
	memcpy(late, own.map, sizeof(late));
	bool moved = false;
	for (UINT x = 0; x < SIDE; x++)
	{
		const auto level = [](float v) { return static_cast<int>(std::lround(std::clamp(std::fabs(v), 0.f, 1.f) * 255)); };
		assert(std::abs(static_cast<int>(shown[SIDE * (SIDE - 1) + x] & 255) - level(late[x])) <= 1);
		moved = moved || std::abs(level(late[x]) - level(early[x])) > 2;
	}
	assert(moved);
	puts("PASS the card reads cameras aimed by a mouse report that came after the present");

	// Edge blur: the shader as it was in v0.6.0, which read the HUD's cover at every pixel, against the one now.
	assert(smear_objects(format, SIDE, SIDE));
	std::string old = SMEAR_SOURCE;
	const std::string now_reads = "	float made_up = smoothstep(-soft, soft, over);\n	if (made_up > 0.001 && shift >= 0.5)\n		made_up *= 1.0 - covered * cover[id.xy].a;\n";
	const size_t at = old.find(now_reads);
	assert(at != std::string::npos);
	old.replace(at, now_reads.size(), "	float made_up = smoothstep(-soft, soft, over) * (1.0 - covered * cover[id.xy].a);\n");
	ComPtr<ID3DBlob> code, errors;
	assert(SUCCEEDED(D3DCompile(old.data(), old.size(), "smear as it was", nullptr, nullptr, "main", "cs_5_0", 0, 0, &code, &errors)));
	D3D12_COMPUTE_PIPELINE_STATE_DESC state = {};
	state.pRootSignature = g_smear_signature.Get();
	state.CS = {code->GetBufferPointer(), code->GetBufferSize()};
	ComPtr<ID3D12PipelineState> was;
	assert(SUCCEEDED(g_device->CreateComputePipelineState(&state, IID_PPV_ARGS(&was))));
	const auto picture = noise();
	bench.put(scene.Get(), picture);
	WarpBench::Pixels blurred[2];
	for (auto &one : blurred)
	{
		smear_edge(bench.list.Get(), own, scene.Get(), layer.Get(), SIDE, SIDE, true, 1.f);
		bench.run();
		one = bench.get(g_smeared.Get());
		std::swap(g_smear_pipeline, was);
	}
	assert(blurred[0] == blurred[1] && blurred[0] != picture);
	puts("PASS edge blur gives the same pixels as v0.6.0's shader");

	if (told)
	{
		UINT64 wrong = 0;
		for (UINT64 i = 0; i < told->GetNumStoredMessages(); i++)
		{
			SIZE_T size = 0;
			told->GetMessage(i, nullptr, &size);
			std::vector<char> bytes(size);
			auto *message = reinterpret_cast<D3D12_MESSAGE *>(bytes.data());
			if (SUCCEEDED(told->GetMessage(i, message, &size)) && message->Severity <= D3D12_MESSAGE_SEVERITY_ERROR)
			{
				printf("D3D12: %s\n", message->pDescription);
				wrong++;
			}
		}
		fflush(stdout);
		assert(wrong == 0);
		puts("PASS no errors from the D3D12 debug layer");
	}
	else
		puts("SKIP D3D12 debug layer checks: the layer is not installed");
}
