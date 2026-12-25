from pathlib import Path
s=Path('src/framewarp.cpp').read_text(encoding='utf8')
# Exercise the real load path without a running ReShade host.
read_move = 'reshade::get_config_value(nullptr, "FrameWarp", "Movement", move)'
assert s.count(read_move) == 1
s = s.replace(read_move, 'test_get_movement(move)')
read_timing = 'reshade::get_config_value(nullptr, "FrameWarp", "FrameGenTiming", timing)'
assert s.count(read_timing) == 1
s = s.replace(read_timing, 'test_get_timing(timing)')
s=s.replace('reshade::log::message(reshade::log::level::info, text);','(void)text;')
start=s.index('static std::wstring beside(')
end=s.index('\n}',start)+2
s=s[:start]+'''static std::wstring beside(const wchar_t *name)
{
    static const auto folder = [] {
        auto dir = std::filesystem::temp_directory_path() / (L"FrameWarpTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        if (!std::filesystem::create_directory(dir)) std::abort();
        return dir;
    }();
    return (folder / name).wstring();
}'''+s[end:]
# The present's steps on a fake swap chain, with a stand-in for NVIDIA's runtime (see warp_tests.h).
def swap(a, b, count=1):
    global s
    assert s.count(a) == count, (a, s.count(a))
    s = s.replace(a, b)
swap('#include "latewarp.h"\n', '#include "latewarp.h"\nstatic bool test_evaluate(ID3D12GraphicsCommandList *list, const WarpInputs &in);\n')
both = '(reshade::api::command_queue *queue, reshade::api::swapchain *swapchain'
for name in ('warp_at_present', 'hud_last'):
    swap('static void ' + name + both, 'template <class Queue, class Chain> static void ' + name + '(Queue *queue, Chain *swapchain')
swap('reshade::api::device *device = swapchain->get_device();\n\tif (device->get_api()', 'auto *device = swapchain->get_device();\n\tif (device->get_api()')
swap('if (!g_warp.tried())', 'if (false)')
swap('if (!g_warp.ready())', 'if (false)')
swap('ran = g_warp.evaluate(list, in);', 'ran = test_evaluate(list, in);')
Path('build/test_addon.cpp').write_text(s,encoding='utf8')
