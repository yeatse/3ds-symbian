// Runs only on the context owner, before notifying the guest of list completion.
void Benchmark(const uint32_t* command) {
  using namespace trace;
  gAborting.store(true, std::memory_order_relaxed);
  RFs fs;
  RFile file;
  _LIT(KReport, "E:\\oot3d\\gpu_bench.csv");
  if (fs.Connect() || file.Replace(fs, KReport, EFileWrite))
    Fatal("benchmark report open", 0);
  auto write = [&](const char* s) {
    if (file.Write(TPtrC8(reinterpret_cast<const TUint8*>(s), std::strlen(s))))
      Fatal("benchmark report write", 0);
  };
  write("mode,iteration,submit_us,finish_us,cpu_us,draws,uniforms,texture,"
        "attrib,toggle,program,buffer,fbo,upload,commands,resources,vertices,"
        "adjacent,unchanged,slot,phase,candidates,submit_cpu_us,finish_cpu_us,"
        "prep_us,prep_cpu_us,peak_stage,peak_at,peak_us,peak_cpu_us,draw_us,"
        "draw_cpu_us,guest_cpu_us,svcs,mixes,probe_cpu_us,check_bytes,"
        "packed_bytes,ebo_indices,ebo_draws,index_cmp_bytes,"
        "group_draws,group_indices,group_bytes\r\n");

  struct Sample {
    Pass pass;
    unsigned iteration, slot, phase;
    Calls gl;
    Stamp prep, start, submitted, end;
    Segments timing;
    int guest_cpu;
    unsigned svcs, mixes;
    int probe;
    unsigned checked;
  };
  auto report = [&](const Sample& r) {
    const auto& c = r.gl;
    const auto& t = r.timing;
    const bool profile = r.pass.kind == Profile;
    char row[512];
    const int n = std::snprintf(
        row, sizeof(row),
        "%s,%u,%u,%u,%d,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,"
        "%u,%u,%u,%d,%d,%u,%d,%u,%u,%u,%d,%d,%d,%d,%u,%u,%d,%u,"
        "%u,%u,%u,%u,%u,%u,%u\r\n",
        r.pass.name, r.iteration, unsigned(r.submitted.wall - r.start.wall),
        unsigned(r.end.wall - r.submitted.wall), CpuDelta(r.start, r.end),
        c.draws, c.uniforms, c.texture, c.attrib, c.toggle, c.program,
        c.buffer, c.fbo, c.upload, commands.Size(), resources.Size(), c.vertices,
        c.adjacent, c.unchanged, r.slot, r.phase, c.candidates,
        CpuDelta(r.start, r.submitted), CpuDelta(r.submitted, r.end),
        unsigned(r.start.wall - r.prep.wall), CpuDelta(r.prep, r.start),
        unsigned(t.peak_stage), t.peak_at, t.peak_us, t.peak_cpu,
        profile ? int(t.draw_us) : -1, profile ? t.draw_cpu : -1,
        r.guest_cpu, r.svcs, r.mixes, r.probe, r.checked,
        c.packed_bytes, c.ebo_indices, c.ebo_draws, c.index_cmp_bytes,
        c.group_draws, c.group_indices, c.group_bytes);
    if (n < 0 || n >= int(sizeof(row))) Fatal("benchmark row", r.slot);
    write(row);
  };
  const unsigned expected = calls.draws;
  const Stamp empty{0, -1};
  report({{Capture, "capture"}, 0, 0, 0, calls, empty, empty, empty, empty,
          {}, -1, 0, 0, -1, 0});
  if (!expected || file.Flush()) Fatal("empty trace or report error", expected);
  RDebug::Printf("OOT3D bench capture draws=%u bytes=%u", expected, resources.Size());
  gDrawTiming = false;
  glFinish();
  CheckFrame("benchmark capture");

  // No formatting, file writes or flushes between timed replays.
  std::vector<Sample> samples;
  constexpr unsigned sweep_size = sizeof(kSweep) / sizeof(Pass);
  samples.reserve(legacy == 1 ? sweep_size * 8 : legacy == 2 ? kRounds * kSlots
                                                             : kStreamRounds * kStreamSlots);
  auto stamp = []() -> Stamp { return {PerfNowUs(), PerfGpuCpuUs()}; };
  auto bytes = [] {
    const auto& a = PerfAccum();
    return a.vbo_check_bytes + a.tex_hash_bytes;
  };
  auto replay = [&](Pass pass, unsigned round, unsigned slot, bool timed) {
    auto event = gWindow->PollInput();
    Check(event.status(), "bench events");
    if (*event && ((**event).kind == display::WindowInputKind::kCloseRequested ||
                   (**event).kind == display::WindowInputKind::kFocusLost))
      return false;
    mode = pass.kind;
    gGroupStreams = mode == Grouped;
    if (mode == BaseStreams) SetStreamPolicy(0);
    if (mode == PackedStreams) SetStreamPolicy(1);
    if (mode == IndexedStreams) SetStreamPolicy(2);
    phase = round & 3;
    const Stamp prep = stamp();
    if (mode != Parse) {
      ClearTargets();
      glFinish();
    }
    EndFrame();
    RestoreParser();
    commands.Rewind();
    resources.Rewind();
    calls = {};
    segments = {};
    const unsigned before = bytes();
    const unsigned index_before = PerfAccum().index_cmp_bytes;
    const auto guest = GuestCpuTimeUs();
    const auto bg = PerfBackgroundCounts();
    const Stamp start = stamp();
    segments.previous = start;
    RunCommandList(command[1], command[2]);
    const Stamp submitted = stamp();
    if (mode != Parse) glFinish();
    const Stamp end = stamp();
    const auto bg_end = PerfBackgroundCounts();
    const auto guest_end = GuestCpuTimeUs();
    segments.Mark(submitted, Tail, calls.candidates);
    CheckFrame("benchmark replay");
    if (!commands.Done() || (mode != Parse && !resources.Done()) ||
        calls.candidates != (mode == Parse ? 0u : expected) ||
        calls.draws != Expected(mode, expected, phase))
      Fatal("benchmark trace mismatch", slot);
    if (segments.backwards || start.wall < prep.wall || end.wall < submitted.wall)
      Fatal("benchmark clock", slot);
    if (timed) {
      calls.index_cmp_bytes = PerfAccum().index_cmp_bytes - index_before;
      samples.push_back({pass, round, slot, phase, calls, prep, start,
                         submitted, end, segments, CpuDelta({0, guest}, {0, guest_end}),
                         bg_end.svcs - bg.svcs, bg_end.mixes - bg.mixes,
                         PerfProbeCpuUs(), bytes() - before});
    }
    return true;
  };
  if (legacy == 1) {
    for (unsigned i = 0; i < sweep_size; ++i)
      for (int j = -3; j < 8; ++j)
        if (!replay(kSweep[i], j < 0 ? 0 : j, i, j >= 0)) goto done;
  } else if (legacy == 2) {
    for (unsigned i = 0; i < 3; ++i)
      if (!replay({Full, "full"}, 0, 0, false)) goto done;
    for (unsigned round = 0; round < kRounds; ++round)
      for (unsigned slot = 0; slot < kSlots; ++slot)
        if (!replay(Interleaved(round, slot), round, slot, true)) goto done;
  } else {
    const auto pass = [](unsigned round, unsigned slot) {
      return legacy == 3 ? StreamPass(round, slot) : GroupPass(slot);
    };
    for (unsigned i = 0; i < 8; ++i)
      if (!replay(legacy == 3 ? Pass{IndexedStreams, "indexed"} : GroupPass(i),
                  0, 0, false)) goto done;
    for (unsigned round = 0; round < kStreamRounds; ++round)
      for (unsigned slot = 0; slot < kStreamSlots; ++slot)
        if (!replay(pass(round, slot), round, slot, true)) goto done;
  }
done:
  for (const auto& sample : samples) report(sample);
  if (file.Flush()) Fatal("benchmark flush", samples.size());
  RDebug::Printf("OOT3D bench samples=%u", unsigned(samples.size()));
  file.Close();
  fs.Close();
  PerfClose();
  gContext->Close();
  gWindow->Close();
  RProcess().Kill(KErrNone);
  for (;;) {}
}
