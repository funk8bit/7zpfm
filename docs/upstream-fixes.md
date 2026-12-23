# Upstream defects handled in the port

7zpfm never edits `vendor/7zip/`. When port code corrects a defect that is also
present in upstream 7-Zip, this register records it. On each upstream upgrade,
check every entry: if upstream has fixed the defect, remove the port correction
and move the entry to "Resolved upstream".

Each entry pins the SHA-256 of the upstream file at the reviewed release. When a
vendored file no longer matches its pin, review the entry against the new file
and re-pin it. Every `ZPF: upstream` marker in port code names a register entry,
so a correction is not added without one.

Reviewed release: 7-Zip 26.06.

## Corrected in port code

### AgentOut property array leak

- Upstream file: `CPP/7zip/UI/Agent/AgentOut.cpp`
  SHA-256 `7b2b83432f6f46b534a09a2d7bf02ad13e44fb3c908ef9a9eec192f01c7c3b50`
- Upstream code: `CAgent::DoOperation` allocates `propValues` with `new[]`,
  then `RINOK(setProperties->SetProperties(...))` returns before `delete []`
  when the format handler rejects a property (for example an unsupported
  method). Each rejected update leaks the property array.
- Port correction: `port/patches/CPP/7zip/UI/Agent/AgentOut.cpp.patch`, marker
  `ZPF: upstream RINOK returns here`. The array is freed before the error is
  returned.
- Upgrade check: drop the hunk if upstream frees the array on that path or
  holds it in an owning container.

### AgentOut update-pairing errors end the process

- Upstream file: `CPP/7zip/UI/Agent/AgentOut.cpp`
  SHA-256 `7b2b83432f6f46b534a09a2d7bf02ad13e44fb3c908ef9a9eec192f01c7c3b50`
- Upstream code: `CAgent::DoOperation` is declared `throw()` (`Z7_COM7F_IMF`,
  `CPP/7zip/IDecl.h`). The update pairing it calls (`GetUpdatePairInfoList`,
  `CPP/7zip/UI/Common/UpdatePair.cpp`) throws a `UString`, for example
  "Duplicate filename in archive" when an added item's name occurs twice in the
  archive. The handler is the `catch (const UString &)` in
  `CAgentFolder::CommonUpdateOperation` (`ArchiveFolderOut.cpp`), outside the
  `throw()` method. Since C++17, `throw()` means `noexcept`, so the exception
  calls `std::terminate` and the whole application aborts. A copy, move or
  update into such an archive leaves an empty temporary file beside it.
- Port correction: `port/patches/CPP/7zip/UI/Agent/AgentOut.cpp.patch`, marker
  `ZPF: upstream UpdatePair.cpp errors escape`. The pairing is wrapped in the
  same catch: the message goes to `UpdateErrorMessage` with "Error: " in front,
  and the operation returns `E_FAIL`. Archive and sources are unchanged.
- Upgrade check: drop the hunk if upstream catches the exception inside
  `DoOperation` or no longer throws from the pairing.

### Agent methods without COM_TRY end the process when memory runs out

- Upstream files: `CPP/7zip/UI/Agent/AgentOut.cpp`
  SHA-256 `7b2b83432f6f46b534a09a2d7bf02ad13e44fb3c908ef9a9eec192f01c7c3b50`,
  `CPP/7zip/UI/Agent/Agent.cpp`
  SHA-256 `ae8ba20818071b76987a4d715994e058927413804411b55dba1caec5934c4786`,
  `CPP/7zip/UI/Agent/ArchiveFolderOpen.cpp`
  SHA-256 `561a537dd7d47b8fe11c62dcd6ac2fbb997581867206a74fb2be1ff5ac9e665c`
- Upstream code: `CAgent::SetFolder`, `SetFiles`, `SetProperties`,
  `DoOperation` and `DeleteItems` (`AgentOut.cpp`), `CAgentFolder::LoadItems`
  (`Agent.cpp`) and `CArchiveFolderManager::OpenFolderFile`
  (`ArchiveFolderOpen.cpp`) are `throw()` and have no `COM_TRY`, unlike most
  of upstream's COM methods. Each allocates: the folder path, input names and
  properties of an update, its input and archive item lists, every item of an
  archive for a delete or Flat View, the new `CAgent` of every archive open.
  An allocation that fails throws `CNewException` (`std::bad_alloc`), and
  `throw()` turns it into `std::terminate`: the application ends, whatever its
  callers catch.
- Port correction: `port/patches/CPP/7zip/UI/Agent/AgentOut.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/UI/Agent/Agent.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/UI/Agent/ArchiveFolderOpen.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`. Each body runs inside
  upstream's own `COM_TRY_BEGIN`/`COM_TRY_END`, so an exception becomes
  `E_OUTOFMEMORY`, as in upstream's other COM methods, and the operation
  reports "out of memory". The archive is unchanged.
- Upgrade check: drop a method's hunks if upstream adds `COM_TRY` to it or
  stops declaring it `throw()`.

### Extraction callback methods end the process when memory runs out

- Upstream file: `CPP/7zip/UI/Common/ArchiveExtractCallback.cpp`
  SHA-256 `03137dc2f4d32554b349395f8045ff45b53c1067ede2bd0a6025cbb8d2fa7b33`
- Upstream code: `CArchiveExtractCallback::ReportExtractResult`, which reports
  a block's data error ("Data error : #0"), and `RequestMemoryUse`, which asks
  before a large dictionary is used, are `throw()` without `COM_TRY`, and both
  allocate a string (the block's name "#0", the item's path). `CloseArc`
  throws when memory runs out, and `CArchiveExtractCallback_Closer`'s
  destructor (`ArchiveExtractCallback.h`) calls it again while that exception
  unwinds: when memory stays exhausted the second exception ends the process,
  at the end of every extraction, Test and hash of archive members.
- Port correction:
  `port/patches/CPP/7zip/UI/Common/ArchiveExtractCallback.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`, and
  `port/patches/CPP/7zip/UI/Common/ArchiveExtractCallback.cpp.patch`, marker
  `ZPF: upstream CloseArc throws twice`. The three bodies run inside
  upstream's own `COM_TRY_BEGIN`/`COM_TRY_END`: the operation reports "out of
  memory", and `CloseArc` returns the failure instead of throwing it.
- Upgrade check: drop a method's hunks if upstream adds `COM_TRY` to it, and
  the `CloseArc` hunks if `CloseArc` or the closer stops throwing twice.

### A first load of the format table that fails stays for the process

- Upstream file: `CPP/7zip/UI/Agent/Agent.cpp`
  SHA-256 `ae8ba20818071b76987a4d715994e058927413804411b55dba1caec5934c4786`
- Upstream code: `LoadGlobalCodecs` sets `g_CodecsObj` to the new table before
  `CCodecs::Load` fills it, and returns early once it is set. A load that runs
  out of memory part way (at the first archive open) keeps the part-filled
  table for the rest of the process: the formats after the failure, and the
  hash handler added last, are missing, so later opens of such archives and
  checksum files fail. `FreeGlobalCodecs` cannot reset it in a build without
  external codecs: it releases the table but leaves `g_CodecsObj` pointing at
  it.
- Port correction: `port/patches/CPP/7zip/UI/Agent/Agent.cpp.patch`, marker
  `ZPF: upstream keeps a part-filled codec table`. A guard from
  `port/core/upstream/agent_hooks.hpp` (`ZpfCodecsLoad`) drops the table, under
  upstream's lock, unless the load completes, so the next open loads it again.
- Upgrade check: drop the hunks if upstream publishes the table only once it
  is loaded, or drops it after a failed load. Upstream's `Formats.IsEmpty()`
  branch calls `FreeGlobalCodecs`, which takes the same lock again (a
  self-deadlock on POSIX); it cannot run here, as the formats are linked in.

### The 7z repack and the coder mixer when a thread fails

- Upstream files: `CPP/7zip/Archive/7z/7zUpdate.cpp`
  SHA-256 `4e6d1dbe0b8a44056b497c7afaaceb91231d0258b5f39f446a280e732fb6a83a`,
  `CPP/7zip/Archive/Common/CoderMixer2.cpp`
  SHA-256 `042af03c76506eb0b5c4590ef42fdf64eff078b6b5af27113708a89c63eb4f0d`
- Upstream code: a Delete or an update of a member in a solid 7z block
  repacks the block, decoding it on a thread of its own (`CThreadDecoder`)
  that feeds the encoder through a `CStreamBinder`. With multithreaded mixing,
  each further coder of a folder (a filter such as BCJ or Delta before LZMA)
  also runs on a thread of its own (`CMixerMT`), for extraction as for
  updates. Seven defects show when a thread fails while the others run:
  - the repack makes the binder's streams before its semaphore and event
    (`Create_ReInit`), so a failure between them releases a semaphore that
    was never made: a hang, or glibc's corrupted-mutex abort;
  - a repack left by an exception or an early return does not wait for its
    decoder thread, which may still use the repack's state;
  - `CCoderMT::Code` releases its streams only once the coder runs, so a
    failure before then keeps them and the coders on the other ends of their
    binders wait forever: extraction of a filtered 7z hangs;
  - an exception from the main coder leaves `CMixerMT::Code` while the other
    coders' threads still use the caller's streams and objects: Add with a
    filter crashes;
  - when a coder's thread cannot be created (the thread limit),
    `CMixerMT::Code` returns with every coder still holding its streams, so
    a repack with a filter waits for its decoder thread forever;
  - running out of memory on a coder's or the decoder's thread is reported
    as `E_FAIL`, which reads as a data error;
  - the decoder thread clears `dataAfterEnd_Error` only inside its `try`,
    after its password string is made, so a failure there leaves the flag
    unset and the repack reads whatever it holds as data after the end.
- Port correction:
  `port/patches/CPP/7zip/Archive/7z/7zUpdate.cpp.patch`, marker
  `ZPF: upstream makes the binder's streams before its events`;
  `port/patches/CPP/7zip/Archive/7z/7zUpdate.cpp.patch`, marker
  `ZPF: upstream leaves a repack without waiting for its decoder thread`;
  `port/patches/CPP/7zip/Archive/7z/7zUpdate.cpp.patch`, marker
  `ZPF: upstream reports running out of memory on the decoder's thread`;
  `port/patches/CPP/7zip/Archive/7z/7zUpdate.cpp.patch`, marker
  `ZPF: upstream clears this only once the try below has started`;
  `port/patches/CPP/7zip/Archive/Common/CoderMixer2.cpp.patch`, marker
  `ZPF: upstream releases the coder's streams only once the coder runs`;
  `port/patches/CPP/7zip/Archive/Common/CoderMixer2.cpp.patch`, marker
  `ZPF: upstream lets an exception from the main coder`;
  `port/patches/CPP/7zip/Archive/Common/CoderMixer2.cpp.patch`, marker
  `ZPF: upstream returns with each coder still holding the streams`;
  `port/patches/CPP/7zip/Archive/Common/CoderMixer2.cpp.patch`, marker
  `ZPF: upstream reports running out of memory on a coder's thread`.
  The binder's events are made first; a waiter declared before the repack's
  streams waits for the decoder thread once they are released; a coder
  releases its streams on any exit, and every coder releases them when a
  thread cannot be created; the mixer waits for its other coders before an
  exception leaves; a worker thread that runs out of memory says so, and the
  decoder's flag is cleared before anything can fail. The
  operation reports "out of memory" or "Can't create thread", and the archive
  is unchanged.
- Upgrade check: drop each hunk if upstream makes the binder's events first,
  waits for the decoder thread on every exit from the repack, releases a
  coder's streams on every exit and when a thread cannot be created, waits
  for the mixer's threads before an exception leaves `CMixerMT::Code`, or
  reports `E_OUTOFMEMORY` from its worker threads.

### Format handlers, streams and coders without COM_TRY end the process when memory runs out

- Upstream files: `CPP/7zip/UI/Common/HashCalc.cpp`
  SHA-256 `9a0df0e7cd937f5576a75a3a1b38a8f6ba1d4e3a91b8d03f1dcf68808426e8fc`,
  `CPP/7zip/UI/Common/UpdateCallback.cpp`
  SHA-256 `ca76aeba1b257f8e552e1f61f74cc8c511fdee9e41ca96c3a34d3927c28016d5`,
  `CPP/7zip/Archive/7z/7zHandler.cpp`
  SHA-256 `40d6e03508a327462baeab2eeb175b4937e601939fc06497d7f2fb4d21cb34ea`,
  `CPP/7zip/Archive/Tar/TarHandler.cpp`
  SHA-256 `343ddfaa45b52d59a067efefd909440d6f0e7946fbf689235dca62a25079e996`,
  `CPP/7zip/Archive/Wim/WimHandler.cpp`
  SHA-256 `0ffed9a8b36b7dd338ff18accbca406c11a48176d85400955f74f811246933c6`,
  `CPP/7zip/Archive/Bz2Handler.cpp`
  SHA-256 `79fc7ce2b8b7586e1bed54e71c6613a23b775261a57774309295448da5aa315f`,
  `CPP/7zip/Archive/GzHandler.cpp`
  SHA-256 `a355f9c1f0516f36512d393e64976c91a60bbc644eb43c3e59dcd9797495b817`,
  `CPP/7zip/Archive/Zip/ZipHandlerOut.cpp`
  SHA-256 `b13f4ac758abb3c53b5c00587fec3ce5a95c1e80c96f61d451cc9ce6524c09a4`,
  `CPP/7zip/Archive/ZstdHandler.cpp`
  SHA-256 `806b555472f9edfc324c82bbdea27d32ee63bf88ebf7a88b29abadd64b4305b6`,
  `CPP/7zip/Archive/LzmaHandler.cpp`
  SHA-256 `bf131a6a5835cd4caf179f22a31188fe537d16ffaba5683b6165e9cc758e5c5a`,
  `CPP/7zip/Archive/FlvHandler.cpp`
  SHA-256 `00e7b8b78a50d876fdc689de2e4c4d4f30ff537ae748f6fc5fa2dcd1cfb80766`,
  `CPP/7zip/Archive/RpmHandler.cpp`
  SHA-256 `b124b4bb9ab3e97349e1475dba896236503bd91587000777c9566d8aa78db7c2`,
  `CPP/7zip/Archive/SwfHandler.cpp`
  SHA-256 `96abf0a4a22c576e1950ba90efca39927dc335fbf124c3917639e2b2c9b3a7a4`,
  `CPP/7zip/Archive/PpmdHandler.cpp`
  SHA-256 `3de8417ffb2bd9223221c7f04bd95606061cafdb120fed0de1c5a5f50ac13bbd`,
  `CPP/7zip/Archive/ApfsHandler.cpp`
  SHA-256 `945e1db7f73be5b0dd63086ca7dbe3166722ab5562d9b25e4e3b000f26173afb`,
  `CPP/7zip/Archive/Udf/UdfHandler.cpp`
  SHA-256 `8e1633b9090b345aa884cb41fcd728c725179aacb8365b6301f8fc82204593a7`,
  `CPP/7zip/Common/OutMemStream.cpp`
  SHA-256 `24b28255af51d0ae5037ebce05599152aa3645af7c44381d0bbdb420342902f0`,
  `CPP/7zip/Archive/Zip/ZipAddCommon.cpp`
  SHA-256 `78cf7d8b18a3e63d5a065ad56c8caa3e8be67d681bfb9e84c5768b14421c338a`,
  `CPP/7zip/Crypto/WzAes.cpp`
  SHA-256 `fbeef3255fdb175bce1d4d150d9f3007ba27d9e43beb66e537b6c87e93e0bb2b`,
  `CPP/7zip/Crypto/Rar5Aes.cpp`
  SHA-256 `dc7be24d61bf68c814a6cf8cee8f5cf0b980da607a5728057b67d6db824e6165`,
  `CPP/7zip/Common/StreamObjects.cpp`
  SHA-256 `c8ffbc43c1cc267098eafc7823b16d5351ebd989f0f175de6fdd4255c634e76d`,
  `CPP/7zip/Common/FileStreams.cpp`
  SHA-256 `3dd954bf17ec8db80c979171813376a76c5138f42597b6cf9859177f51b17bfc`
- Upstream code: these `throw()` methods have no `COM_TRY`, and each
  allocates a C++ string, vector or object, or a BSTR, which comes from
  `malloc` and throws when it is not given (`CPropVariant`, `PropVariant.cpp`).
  An exception that leaves a `throw()` method ends the process:
  - item and archive properties: the hash handler's `GetProperty` (every
    path, so opening any checksum file) and `GetArchiveProperty`; the 7z
    handler's `GetProperty` (the Method column, for a method it does not
    abbreviate); `GetProperty` of the FLV, RPM, SWF and SWFc handlers and
    of LZMA; `GetArchiveProperty` of tar, zstd,
    LZMA and PPMd (Properties); the update callback's `GetRootProp` (an
    update of a checksum file);
  - the options of an Add: `SetProperties` of tar, wim, bzip2, gzip and zip,
    and the zip encoder's LZMA `SetCoderProperties`;
  - extraction: `GetStream` of the APFS and UDF handlers, PPMd's `Extract`,
    `CCachedInStream::Read` (the cramfs handler makes its decoder there),
    WinZip AES `CryptoSetPassword` (a zip Add or Extract with AES) and the
    RAR5 decoder's `Init` (it copies the key into a shared cache);
  - a multithreaded zip Add: `COutMemStream::Write`, on the compressing
    thread;
  - `CInFileStream::Read`: when a read fails, the update callback's hook
    builds a message.
- Port correction:
  `port/patches/CPP/7zip/UI/Common/HashCalc.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/UI/Common/UpdateCallback.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/7z/7zHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/Tar/TarHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/Wim/WimHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/Bz2Handler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/GzHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/Zip/ZipHandlerOut.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/ZstdHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/LzmaHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/FlvHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/RpmHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/SwfHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/PpmdHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/ApfsHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/Udf/UdfHandler.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Common/OutMemStream.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Archive/Zip/ZipAddCommon.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Crypto/WzAes.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Crypto/Rar5Aes.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Crypto/Rar5Aes.cpp.patch`, marker
  `ZPF: upstream leaves the shared key half copied`;
  `port/patches/CPP/7zip/Common/StreamObjects.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`;
  `port/patches/CPP/7zip/Common/FileStreams.cpp.patch`, marker
  `ZPF: upstream throw() method without COM_TRY`.
  Each body (in `FileStreams.cpp`, the read-error branch) runs inside
  upstream's own `COM_TRY_BEGIN`/`COM_TRY_END`, as most of upstream's COM
  methods do: the exception becomes `E_OUTOFMEMORY` and the operation reports
  "out of memory". The hash handler's `GetProperty` had its `COM_TRY`
  commented out upstream. The RAR5 decoder copies its key into the shared
  cache member by member, the derived keys before the password; a copy that
  runs out of memory would leave new keys under the old password and salt,
  so the cache is marked unusable until the copy completes.
- Upgrade check: drop a method's hunks if upstream adds `COM_TRY` to it or
  stops declaring it `throw()`.

### Threads without a handler end the process when memory runs out

- Upstream files: `CPP/7zip/Archive/Zip/ZipUpdate.cpp`
  SHA-256 `cc23befb48a92cc6b33faefe17c138d2b394cc4c04796139fa85d229f90de7cc`,
  `CPP/7zip/UI/Common/Bench.cpp`
  SHA-256 `02ff5080e4c08e936bc4140bb1ebb206ea2a21643d7492943da956bfc0d2dbbe`
- Upstream code: the compressing thread of a multithreaded zip Add
  (`CThreadInfo::WaitAndCode`) and the benchmark's decoding thread
  (`DecodeThreadFunction`) have no exception handler, so an exception from
  `CAddCommon::Compress` or `CEncoderInfo::Decode`, such as running out of
  memory, ends the process. The benchmark's encoding thread has one, which
  reports running out of memory as `E_FAIL`, a data error.
- Port correction:
  `port/patches/CPP/7zip/Archive/Zip/ZipUpdate.cpp.patch`, marker
  `ZPF: upstream thread without a handler`;
  `port/patches/CPP/7zip/UI/Common/Bench.cpp.patch`, marker
  `ZPF: upstream thread without a handler`;
  `port/patches/CPP/7zip/UI/Common/Bench.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`.
  The thread catches the exception and reports it as its result:
  `E_OUTOFMEMORY` for running out of memory (a C++ allocation, or upstream's
  `kMemException`, a string from `malloc`), `E_FAIL` otherwise, as the coder
  mixer's threads do; the benchmark's encoding thread does the same.
- Upgrade check: drop a hunk if upstream adds a handler to the thread.

### Running out of memory reported as another error

- Upstream files: `CPP/7zip/Archive/Zip/ZipHandler.cpp`
  SHA-256 `579287a77ab8213851638c574126e613109a0571701bc4b719fcc572458d0641`,
  `CPP/7zip/Archive/Zip/ZipIn.cpp`
  SHA-256 `ce1d84afb8126b1a86542128e8919177d3afdf9d7b4994c0c47db66ea2cc0388`,
  `CPP/7zip/UI/Agent/AgentOut.cpp`
  SHA-256 `7b2b83432f6f46b534a09a2d7bf02ad13e44fb3c908ef9a9eec192f01c7c3b50`,
  `CPP/7zip/Archive/Zip/ZipUpdate.cpp`
  SHA-256 `cc23befb48a92cc6b33faefe17c138d2b394cc4c04796139fa85d229f90de7cc`,
  `CPP/7zip/UI/Common/OpenArchive.cpp`
  SHA-256 `bbf3043c79fa6a79d6adbcd552b5b5ccbf991b20a605d84e2d6159bfe3c706a4`,
  `CPP/7zip/Compress/Rar3Decoder.cpp`
  SHA-256 `fee600a4b359a12fc38a4a95f057d075a5f34a1eea9ba545915de9049d006d96`,
  `CPP/7zip/Archive/Chm/ChmHandler.cpp`
  SHA-256 `c39323da10cdc7a6f97a1f09945d496b00227641a60a9338d460df0c9fdb44aa`,
  `CPP/7zip/Archive/LzhHandler.cpp`
  SHA-256 `659d9f58fc14a02a8d9cb3918f9b5ea3b144e32825a091dfb7bd23add7fb4502`,
  `CPP/7zip/Archive/FlvHandler.cpp`
  SHA-256 `00e7b8b78a50d876fdc689de2e4c4d4f30ff537ae748f6fc5fa2dcd1cfb80766`,
  `CPP/7zip/Archive/SwfHandler.cpp`
  SHA-256 `96abf0a4a22c576e1950ba90efca39927dc335fbf124c3917639e2b2c9b3a7a4`
- Upstream code: these places turn running out of memory into another
  result:
  - the zip decoder reports any failure of `CryptoSetPassword` as a wrong
    password. Upstream's WinZip AES `CryptoSetPassword` ends the process
    instead (above); contained, it would read as a wrong password;
  - `CInArchive::Read_LocalItem_After_CdItem` reports any exception while it
    reads a member's local header as a headers error, and the zip update
    (`ZipUpdate.cpp`, four callers) reports any failure of that reader for a
    kept member as "not supported";
  - `CArchiveLink::Open` treats a failure to get the stream of an archive's
    main subfile (the payload of an .rpm, for example) as "no inner archive"
    and silently shows the outer archive;
  - `CAgent::DoOperation` reports an exception while it copies the
    compression properties as `E_FAIL`, a data error; only that copy can
    throw there;
  - the RAR 2.9 to 4 decoder's `CDecoder::Code` reports every exception but a
    read error as a data error. Upstream's comment there guesses that a
    failed allocation comes from damaged data, but only the filters'
    allocations throw there, and they are bounded (at most 8193 filters, each
    allocation at most 8 KB);
  - the CHM, LZH, FLV and SWF handlers' `Open` catches every exception
    and returns `S_FALSE`, so running out of memory while one opens reads as
    not an archive, and 7zpfm says "no suitable archive format".
- Port correction:
  `port/patches/CPP/7zip/Archive/Zip/ZipHandler.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Archive/Zip/ZipIn.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/UI/Agent/AgentOut.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Archive/Zip/ZipUpdate.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/UI/Common/OpenArchive.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Compress/Rar3Decoder.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Archive/Chm/ChmHandler.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Archive/LzhHandler.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Archive/FlvHandler.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`;
  `port/patches/CPP/7zip/Archive/SwfHandler.cpp.patch`, marker
  `ZPF: upstream reports running out of memory as`.
  Each returns `E_OUTOFMEMORY`, so the operation reports "out of memory".
- Upgrade check: drop a hunk if upstream reports `E_OUTOFMEMORY` there.

### A read error in a throw() byte reader ends the process

- Upstream file: `CPP/7zip/Compress/ImplodeDecoder.cpp`
  SHA-256 `b9960b13b9d2f9bb886fa534d411ab50baed6719ebfe5246930550446470be7a`
- Upstream code: `CInBuffer` throws `CInBufferException` when a read of the
  archive fails, and the zip Implode decoder reads it inside a `throw()`
  function, so a read error, such as EIO from a failing disk, ends the
  process: `CHuffmanDecoder::Decode` is `throw()` and refills the bit buffer.
  The exception cannot simply be caught where it arises: `Decode` returns a
  symbol, its `throw()` being declared in a header that other files include.
  The RAR 2.9 to 4 PPMd case is resolved upstream (below).
- Port correction:
  `port/patches/CPP/7zip/Compress/ImplodeDecoder.cpp.patch`, marker
  `ZPF: upstream throw() byte reader`. `CodeReal` refills the bit buffer
  before each `Decode` call, so `Decode` reads no byte and the exception
  reaches `Code`'s handler, which returns the read's error, as for the other
  reads of that decoder.
- Upgrade check: drop the hunk if upstream stops reading inside that
  `throw()` function. Otherwise check that every `Decode` call in the Implode
  `CodeReal`, including any upstream adds, follows a refill.

### Packed 7z headers take any amount of memory, and no Cancel

- Upstream file: `CPP/7zip/Archive/7z/7zIn.cpp`
  SHA-256 `8120be5248c001ff799c724b4daf4f1dc22aa4768fe01b355bd9269ff6cb87f8`
- Upstream code: `CInArchive::ReadAndDecodePackedStreams` allocates the size a
  7z's packed headers claim and unpacks them with no progress. Opening an archive
  of 3 KB can take 4 GB or more, up to all of the RAM, and a Cancel waits until the
  headers are unpacked.
- Port correction: `port/patches/CPP/7zip/Archive/7z/7zIn.cpp.patch`, markers
  `ZPF: upstream allocates whatever size the headers claim` and
  `ZPF: upstream unpacks the headers without asking`. Headers that claim more than
  17/32 of the RAM, upstream's own limit for decoding, are out of memory, and the
  open callback is asked while they are unpacked.
- Upgrade check: drop the hunks if upstream limits the size and passes a progress
  to `decoder.Decode` there.

### A 7z whose packed headers do not unpack gives no error

- Upstream file: `CPP/7zip/Archive/7z/7zIn.cpp`
  SHA-256 `8120be5248c001ff799c724b4daf4f1dc22aa4768fe01b355bd9269ff6cb87f8`
- Upstream code: `CInArchive::ReadAndDecodePackedStreams` returns the decoder's
  `S_FALSE` without setting `ThereIsHeaderError`, which it sets when the headers
  unpack but have the wrong size or checksum. The archive is known as a 7z, but
  no error says why it does not open.
- Port correction: `port/patches/CPP/7zip/Archive/7z/7zIn.cpp.patch`, marker
  `ZPF: upstream says no error for headers that do not unpack`. It is a header
  error, unless the headers are encrypted, when the password may be wrong.
- Upgrade check: drop the hunk if upstream sets the error there.

### Checksum file lists an unreadable file with the hash of no data

- Upstream file: `CPP/7zip/UI/Common/HashCalc.cpp`
  SHA-256 `9a0df0e7cd937f5576a75a3a1b38a8f6ba1d4e3a91b8d03f1dcf68808426e8fc`
- Upstream code: `NHash::CHandler::UpdateItems`, which writes the file for
  "SHA-256 -> name.sha256", skips reading an item whose stream the callback
  declines (`GetStream` returns `S_FALSE`) but still writes its line, with the
  SHA-256 of no data. A file that cannot be opened is listed as an empty file.
- Port correction: `port/core/ops/checksum_zpfm.cpp`, marker
  `ZPF: upstream writes the hash of no data`. The walk opens each file before
  the update and leaves out, and reports, one that cannot be opened; one that
  cannot be opened when the update reads it stops the update, as a read failure
  does, so no wrong line is written.
- Upgrade check: drop the pre-check if upstream leaves out an item whose stream
  is declined.

### An edited copy that cannot be read removes its member

- Upstream file: `CPP/7zip/UI/FileManager/PanelItemOpen.cpp`
  SHA-256 `2e61e406b89a18a3799ea2fe7a19f2ea20d26f7ec7a485af0f8fb4c67bd93a32`
- Upstream code: after View or Edit, `MyThreadFunction` sees the temporary
  copy changed and, on Yes, `OnOpenItemChanged` updates the archive from it.
  When the copy cannot be read, the update leaves the member out and the copy
  is then deleted: the archive loses the member and the edits are gone.
- Port correction: `port/core/ops/external_zpfm.cpp`, marker
  `ZPF: upstream drops an edited member it cannot read`, where a copy that
  cannot be read is a failure of `zpf_external_check`, with its reason and
  path; `port/core/models/extract_plan_zpfm.cpp`, marker
  `ZPF: upstream drops an edited member it cannot read`, where the external
  file's plan, which every frontend follows, then neither asks nor writes
  back: the archive stays as it was and the copy is kept, its path said.
- Upgrade check: drop the plan's check if upstream keeps the member and the
  copy when the copy cannot be read.

### A copy into its own folder says "move", a move says "copy"

- Upstream file: `CPP/7zip/UI/FileManager/FSFolderCopy.cpp`
  SHA-256 `9e3728bf2ad8c6f809019c7f2a7059b98ef85e7094c84cdda5fb5e6443e58c86`
- Upstream code: `CopyFolder` refuses a destination inside the folder being
  copied with `state.MoveMode ? "Cannot copy folder onto itself" : "Cannot
  move folder onto itself"`: the two words are swapped.
- Port correction: `port/core/ops/transfer_zpfm.cpp`, marker
  `ZPF: upstream swaps the copy and move wording`, and
  `port/core/models/transfer_target_zpfm.cpp` (the Copy and Move dialog's refusal,
  `zpf_transfer_refusal_text`, which both frontends show), marker
  `ZPF: upstream swaps the copy and move wording`. A copy says "Cannot copy
  folder onto itself", a move "Cannot move folder onto itself".
- Upgrade check: drop the note when upstream picks the words correctly; the
  port's wording then matches it.

### A file that cannot be deleted reports its folder as not empty

- Upstream file: `CPP/Windows/FileDir.cpp`
  SHA-256 `8f8528714fd788af2955cd949e1c59504c84551af8376f21629de3755af57506`
- Upstream code: `RemoveDirWithSubItems` goes on past items it cannot remove
  and keeps the last one's error, but for a file it sets `isError = false`, so
  the failure is forgotten (an earlier subfolder's too), the folder's
  `RemoveDir` is tried, and the delete fails with "The directory is not empty".
- Port correction: `port/core/os/folder_walk.hpp`, marker
  `ZPF: upstream forgets a file it cannot delete`. A file is counted like a
  subfolder: the rest is removed, the folder is kept without trying it, and the
  delete fails with the last item's reason.
- Upgrade check: drop the note when upstream sets `isError = true` for files.

### A FIFO or device read as a file waits without end

- Upstream file: `CPP/Windows/FileIO.cpp`
  SHA-256 `400ffdd5921d44e8e9c04a10e8cd658ab878edd1cf774395462820551092003b`
- Upstream code: `CFileBase::OpenBinary` opens what it is given with
  `open(2)`, and `CInFile::Open` checks nothing of its kind. Off Windows a FIFO
  put where a file was (an Add input replaced after the scan), a FIFO given as
  an archive, or one a checksum file names, blocks the open until something
  writes to it, and a device is read without end; cancelling cannot reach a
  thread blocked in `open`.
- Port correction: `port/core/os/native_io.hpp`, marker
  `ZPF: upstream waits on a FIFO without end`. The open that hunk 2 of
  `port/patches/CPP/Windows/FileIO.cpp.patch` routes every upstream file open
  through refuses a FIFO, device or socket for a read (ENOTSUP, "not
  supported") before it opens it and again on the descriptor, which it opens
  non-blocking.
- Upgrade check: drop the refusal if upstream's reads refuse special files.

### Paths longer than the system takes whole fail off Windows

- Upstream files: `CPP/Windows/FileDir.cpp`
  SHA-256 `8f8528714fd788af2955cd949e1c59504c84551af8376f21629de3755af57506`,
  `CPP/Windows/FileFind.cpp`
  SHA-256 `28bb264b36cbd4282d65e2abf67397e5bb3f0a98536b22b14b84f233a442944e`,
  `CPP/Windows/FileLink.cpp`
  SHA-256 `b89829d50c15059c39f02d4807de100d307707b0a6610ef6042b9a885b116efb`,
  `CPP/Windows/FileIO.cpp`
  SHA-256 `400ffdd5921d44e8e9c04a10e8cd658ab878edd1cf774395462820551092003b` and
  `CPP/7zip/UI/Common/ArchiveExtractCallback.cpp`
  SHA-256 `03137dc2f4d32554b349395f8045ff45b53c1067ede2bd0a6025cbb8d2fa7b33`
- Upstream code: off Windows these call the system with whole paths (`open`,
  `stat`, `mkdir`, `rename`, `opendir` and the rest), which it refuses at
  PATH_MAX bytes or more (1,024 on macOS, 4,096 on Linux) with ENAMETOOLONG.
  Extraction into a deep folder, Add of a deep tree, and anything staged in a
  folder whose path the stage brings near the limit lose the items past it.
  Upstream's Windows build retries the same calls with super paths.
- Port correction: `port/core/upstream/vendor_os.h`, marker
  `ZPF: upstream calls the system with whole paths`. It is forced into exactly
  these five sources (`port/CMakeLists.txt`, `ZPF_VENDOR_OS_SOURCES`), which
  are compiled as upstream wrote them, and makes their path calls through the
  operating system's edge (`port/core/os/os_edge.hpp`, `zpf::os::sys`), which
  opens a long path's folders in parts shorter than PATH_MAX, each relative to
  the one before, and makes the call on the last name.
- Upgrade check: confirm that the sources the header is forced into make no
  path call it does not route; drop the routing if upstream's POSIX code
  reaches long paths itself.

### Running out of memory in a 7z block lists its unread files as data errors

- Upstream files: `CPP/7zip/Archive/7z/7zExtract.cpp`
  SHA-256 `189f607ca66658b62f292cdecf7168ccd951d050c8ccc07c23326c079ab4e4c5`,
  `CPP/7zip/Archive/Chm/ChmHandler.cpp`
  SHA-256 `c39323da10cdc7a6f97a1f09945d496b00227641a60a9338d460df0c9fdb44aa`
- Upstream code: `CHandler::Extract` catches any exception from a block's
  decoding (`catch(...)`), calls `FlushCorrupted(kDataError)` for the files of
  the block not yet written, then rethrows. When the exception is a failure to
  allocate, each of those files is reported as a data error although it was
  never read; the extraction then ends with out of memory. The CHM handler
  flushes the same way from its own `catch(...)` and goes on.
- Port correction: `port/core/ops/transfer_zpfm.cpp`, marker
  `ZPF: upstream flushes an unread block as data errors`. A failure reported
  while an out-of-memory exception is being handled is neither listed nor
  counted; the exception is kept and stops the operation, which reports out
  of memory. A failure reported while any other exception is handled is real
  (CHM reports a damaged LZX block from its own catch) and is listed.
- Upgrade check: drop the note when upstream stops flushing the block from its
  `catch(...)`.

### An input a handler keeps open calls into a freed update callback

- Upstream files: `CPP/7zip/Common/FileStreams.cpp`
  SHA-256 `3dd954bf17ec8db80c979171813376a76c5138f42597b6cf9859177f51b17bfc`,
  `CPP/7zip/UI/Agent/AgentOut.cpp`
  SHA-256 `7b2b83432f6f46b534a09a2d7bf02ad13e44fb3c908ef9a9eec192f01c7c3b50`,
  `CPP/7zip/UI/Common/Update.cpp`
  SHA-256 `8efad6b55be29458c5849e544b7cf808abddb96194ca3742b9e2f9fa153e03a8`
- Upstream code: an input stream calls its update callback through a raw
  pointer when it goes (`CInFileStream::~CInFileStream`,
  `Callback->InFileStream_On_Destroy`). The callback belongs to the
  operation: `CAgent::DoOperation` holds it in a local `CMyComPtr2_Create`, and
  7zG's `Compress` checks `AreAllFilesClosed()` ("There are unclosed input
  files:") and then returns, releasing it. A format handler that keeps an
  input past the update, which is what that check looks for, later destroys
  the stream into freed memory.
- Port correction: `port/core/upstream/agent_hooks_zpfm.cpp`, marker
  `ZPF: upstream frees the update callback under an open input`. The port
  holds the callback for the scan (`zpf_agent_scan_configure`); when inputs
  are still open after the update, it keeps the callback for the life of the
  process instead of releasing it, so it outlives the streams that point at
  it. The scan's end (`ZpfArchiveScan::~ZpfArchiveScan`, marker `ZPF: the
  same correction on every exit of the scan`) does the same whatever ended
  the update: a write that failed, an exception, or a copy into an archive
  view (CopyFrom), which never asks for the open inputs. Only a faulty
  handler reaches this path, and the callback stays reachable.
- Upgrade check: drop the detach when upstream keeps the callback alive for
  open inputs, or the stream no longer calls it through a raw pointer.

### The status bar's selected size wraps past 2^64

- Upstream file: `CPP/7zip/UI/FileManager/PanelListNotify.cpp`
  SHA-256 `5b962e698f76e4f9eb1608f881d637afbc754497d5a3a4d095ca1d37a8b998f0`
- Upstream code: `CPanel::Refresh_StatusBar` adds the selected items' sizes
  into a `UInt64` with no check. Item sizes come from the archive, so items
  that claim 2^63 bytes each show a small or zero total.
- Port correction: `port/core/models/display_zpfm.cpp`, marker
  `ZPF: upstream wraps the selected size`. `zpf_display_status` flags a sum
  that would pass 2^64, and both frontends show "Unavailable" in its place.
- Upgrade check: drop the note when upstream checks the sum or saturates it.

### Local times take today's offset

- Upstream file: `CPP/Common/MyWindows.cpp`
  SHA-256 `1af0079a6058e3dfea025fca2a263a223cc8541d60ec7e659a8e01f632abc801`
- Upstream code: the POSIX `FileTimeToLocalFileTime`, which
  `ConvertUtcFileTimeToString2` calls for a local time, subtracts
  `TIME_GetBias()`, the offset of `time(NULL)`. Every time therefore gets the
  offset of today: in summer a January file shows an hour late, in winter a
  July one an hour early. `TIME_GetBias` also uses `localtime` and `gmtime`,
  whose results are shared between threads.
- Port correction: `port/core/models/display_text_zpfm.cpp`, marker
  `ZPF: upstream applies today's offset to every time`. `zpf::time_text`
  converts each time with the offset at that time (`localtime_r`), then
  formats it as upstream does; the panels' columns, the status bar, the core's
  list cells, Properties and the replace question use it. A time the system
  cannot place keeps upstream's conversion. Archives are written as upstream
  writes them.
- Upgrade check: drop the note when upstream's conversion uses the offset at
  the converted time.

### The Options dialog forgets the times chosen when the precision changes

- Upstream file: `CPP/7zip/UI/GUI/CompressDialog.cpp`
  SHA-256 `09e4ea3b2197ca7ead6d2bd4d25c517aa13163c55b23232d26e1de646ea86ecf`
- Upstream code: `COptionsDialog::SetTimeMAC`, which runs when a precision is
  chosen (`OnCommand`) and when the precision's ":" box is cleared
  (`On_CheckBoxSet_Prec_Clicked`), sets each time's boxes from the values the
  dialog opened with (`cd->Get_FormatOptions()`), not from those it has just
  stored (`Store_TimeBoxes`): a time set or cleared in the dialog before the
  precision changes is lost.
- Port correction: `port/core/models/compress_zpfm.cpp`, marker
  `ZPF: upstream redraws the times from the opening values`
  (`zpf_compress_options_view`, which both frontends show). The boxes show the
  choices being edited.
- Upgrade check: drop the note when upstream's `SetTimeMAC` reads the dialog's
  stored values.

### A comment written over a comment file that could not be read

- Upstream file: `CPP/7zip/UI/FileManager/FSFolder.cpp`
  SHA-256 `e8ebb9e1bce512a72bca420319913fb7c1deb2b98f0cc2adecf9281d8b678175`
- Upstream code: `CFSFolder::SetProperty` (kpidComment) adds the comment to
  the pairs `LoadComments` read from the folder's descript.ion, and
  `SaveComments` writes them all back over the file, ignoring a write that
  fails. When `LoadComments` could not read the file (too large, unreadable),
  the pairs are empty and every other comment is lost; text that is not UTF-8
  is read with its bytes escaped, and the escapes are written back as other
  characters. `ChangeComment` proposes a comment up to a 0x04 character, so
  OK without a change drops what another program stored after it.
- Port correction: `port/core/ops/folder_zpfm.cpp`, marker
  `ZPF: upstream writes over a comment file it could not read`.
  `zpf_mutate_comment_set` replaces descript.ion only when it was read whole
  as UTF-8 (a regular file, no NUL), through a stage renamed over it, and
  says why otherwise; a write that fails is said; a comment left as proposed
  keeps the text after its 0x04 character.
- Upgrade check: drop the note when upstream refuses to save comments it
  could not load.

### A drop on the drive list outside a drive asks and then fails

- Upstream file: `CPP/7zip/UI/FileManager/PanelDrag.cpp`
  SHA-256 `c84c40461f60d83af95ff6e894c463f381cf5cfeff388f31bae22fe9aaa90035`
- Upstream code: `CDropTarget::Drop` takes a drop on the drives folder with no
  drive under the pointer as a copy into a folder that supports operations
  (`k_Copy_ToArc`): it asks "Confirm File Copy" and then `CopyFromNoAsk`
  fails, since `CFSDrives` has no `CopyFrom` (`FSDrives.cpp`).
- Port correction: `port/core/models/transfer_target_zpfm.cpp`, marker
  `ZPF: upstream asks to copy onto its drive list and then fails`.
  `zpf_transfer_drop` refuses such a drop, so the pointer shows it is not
  taken; a drop on a volume's row goes into the volume, as upstream's on a
  drive.
- Upgrade check: drop the note when upstream's drives folder refuses the drop
  or copies it.

### A drop onto an archive that cannot be changed asks and then fails

- Upstream file: `CPP/7zip/UI/FileManager/PanelDrag.cpp`
  SHA-256 `c84c40461f60d83af95ff6e894c463f381cf5cfeff388f31bae22fe9aaa90035`
- Upstream code: `CDropTarget::Drop` takes every drop onto an archive as a
  copy into it, asks "Confirm File Copy", and only then finds that the
  archive's format or state takes no new items.
- Port correction: `port/backends/qt/file_clipboard.cpp`, marker
  `ZPF: upstream asks to copy into an archive it cannot change`,
  `port/backends/swift/FileClipboard.swift`, marker
  `ZPF: upstream asks to copy into an archive it cannot change`, and
  `port/backends/gtk/file_clipboard.cpp`, marker
  `ZPF: upstream asks to copy into an archive it cannot change`. The archive
  refuses the drop as the pointer enters, from the core's state of the open
  archive (the paste gate).
- Upgrade check: drop the note when upstream checks the archive before it
  asks.

### Delete Temporary Files asks about one item and deletes another

- Upstream file: `CPP/7zip/UI/FileManager/BrowseDialog2.cpp`
  SHA-256 `a542b39efb8e1c511c9ad82c677c060c302f0ce6b0a04143390ae8a8621f5e50`
- Upstream code: `CBrowseDialog2::OnDelete` takes a reference into the list
  (`_files`), then `PrintFileProps` reads the item again for the question
  and, when it has gone, shows the error and reloads the list. The question
  then reads the replaced list through the old reference, and Yes deletes
  `_items[indices[0]]` of the new list: another item, or one past the end.
- Port correction: `port/core/ops/scratch_zpfm.cpp`, marker
  `ZPF: upstream asks about one item and deletes another`. An item that
  cannot be read for the question is said, the list is read again and
  nothing is asked; Delete checks each row's identity before removing it.
- Upgrade check: drop the note when upstream keeps no reference across the
  reload, or asks nothing after it.

### Delete Temporary Files shows an empty Properties box for an item that has gone

- Upstream file: `CPP/7zip/UI/FileManager/BrowseDialog2.cpp`
  SHA-256 `a542b39efb8e1c511c9ad82c677c060c302f0ce6b0a04143390ae8a8621f5e50`
- Upstream code: `CBrowseDialog2::Show_FileProps_Window` shows the box
  `PrintFileProps` fills; when the item has gone, `PrintFileProps` shows the
  error and reloads the list, and fills nothing: an empty Properties box
  follows the error.
- Port correction: `port/backends/qt/scratch_store.cpp`, marker
  `ZPF: upstream shows an empty Properties box for an item that has gone`;
  `port/backends/swift/TemporaryFiles.swift`, marker
  `ZPF: upstream shows an empty Properties box for an item that has gone`;
  `port/backends/gtk/temp_files.cpp`, marker
  `ZPF: upstream shows an empty Properties box for an item that has gone`.
  The error is said and the list read again; no box follows.
- Upgrade check: drop the note when upstream shows no box after the error.

### The link refusal is misspelled

- Upstream file: `CPP/7zip/UI/FileManager/BrowseDialog2.cpp`
  SHA-256 `a542b39efb8e1c511c9ad82c677c060c302f0ce6b0a04143390ae8a8621f5e50`
- Upstream code: opening a link from the list says "link openning was
  blocked by 7-Zip", untranslated.
- Port correction: `port/core/ops/scratch_zpfm.cpp`, marker
  `ZPF: upstream spells it "link openning was blocked by 7-Zip"`. The words
  are "Link opening was blocked by 7-Zip.", translated.
- Upgrade check: drop the note when upstream corrects the spelling.

### The tree proxy copies a name that has been freed

- Upstream file: `CPP/7zip/UI/Agent/AgentProxy.cpp`
  SHA-256 `5919cfbb76814f1369e65079fa9a59814d3002d9da8f591881628130f26f7036`
- Upstream code: `CProxyArc2::Load`, which lists tree-structured archives
  (WIM, FAT, APFS, XAR, ext, HFS, NTFS), reads an item's name that the handler
  does not give as a raw string through `GetProperty(kpidName)` into a
  `CPropVariant` declared inside an `else` block, then copies the name after
  that block, when the property has freed it. On Linux and macOS the freed
  memory is reused at once: WIM, FAT, APFS and XAR names come out as garbage,
  and operations on those items fail "not found". It is a heap
  use-after-free.
- Port correction: `port/patches/CPP/7zip/UI/Agent/AgentProxy.cpp.patch`, marker
  `ZPF: upstream frees the name before copying it`. The property is declared
  where it lives until the copy.
- Upgrade check: drop the hunk when upstream copies the name inside the
  property's scope.

### A WIM update loses the folders of a path it lists reduced

- Upstream files: `CPP/7zip/Archive/Wim/WimHandlerOut.cpp`
  SHA-256 `5dcbc0e57029c48eefed4ad55dab4dfb841b728e6d4f67861fa41d1e2f006698`,
  `CPP/7zip/Archive/Wim/WimIn.cpp`
  SHA-256 `d3d693adf50a817a1986166b3b434dd141f1a7a09b7450a5a38baebe2461ff83`
- Upstream code: the WIM handler lists an item whose path is deeper than
  4,096 levels, or 32,768 UTF-16 units or longer, as
  `[LONG_PATH]/[LONG_PATH_ITEM]` (`CDatabase::GetItemPath`). An update takes
  each unchanged item's path from that same property (`GetOutProperty`), so
  renaming, deleting or adding anything in such an archive writes those items
  back under the placeholder: their folders are lost, and the update reports
  success. `7zz rn` does the same; upstream's `CAgent::CanUpdate` guards only
  the names its path proxy changed.
- Port correction: `port/core/ops/transfer_zpfm.cpp`, marker
  `ZPF: upstream writes a reduced WIM path back as its placeholder`. An
  archive listed through the tree proxy that holds such a path is not
  changed: every change (Rename, Delete, Create Folder, a copy or move into
  it or out of it, Add to Archive) is refused as unaddressable, the reason a
  path the path proxy changed already gives.
- Upgrade check: drop the refusal when upstream refuses such an update or
  writes the real path back.

### An archive folder's compare answers "equal" when it cannot compare

- Upstream file: `CPP/7zip/UI/Agent/Agent.cpp`
  SHA-256 `ae8ba20818071b76987a4d715994e058927413804411b55dba1caec5934c4786`
- Upstream code: `CAgentFolder::CompareItems`, the order the panel sorts an
  archive's items by, catches every exception and answers 0, "equal", and
  `CompareItems3` compares a value `GetProperty` could not read, for want of
  memory, as no value. A later compare of the same items answers their real
  order, so one sort sees two orders of the same items: `std::sort` then has
  no strict weak ordering, and libc++'s and libstdc++'s partitions can read
  past the range they sort. A compare fails, and a value is not read, only
  when memory runs out during a sort (a Flat View's prefixes, a column of
  text, or Size, Packed Size and CRC, whose reader throws when the handler's
  `GetProperty` fails, which handlers do only through `COM_TRY_END`).
- Port correction: `port/patches/CPP/7zip/UI/Agent/Agent.cpp.patch`, marker
  `ZPF: upstream compares as equal what it cannot compare`. A read that runs
  out of memory throws, and the catch keeps any failure for the panel's sort
  (`zpf_agent_compare_failed`, `port/core/upstream/agent_hooks_zpfm.cpp`, which takes
  the reader's thrown number as out of memory), which stops with it and keeps
  the order it had.
- Upgrade check: drop the hunks when upstream's compare reports a failure
  instead of answering "equal".

### An Open Inside that fails on disk is said twice

- Upstream file: `CPP/7zip/UI/FileManager/PanelItemOpen.cpp`
  SHA-256 `2e61e406b89a18a3799ea2fe7a19f2ea20d26f7ec7a485af0f8fb4c67bd93a32`
- Upstream code: `CPanel::OpenItem` opens a file as an archive with
  `OpenAsArc_Msg`, which shows the failure (an error reading it, a password
  declined), and then, for any failure but `S_FALSE` and a cancel, shows the
  same error again with `MessageBox_Error_HRESULT`.
- Port correction: `port/core/models/navigation_zpfm.cpp`, marker
  `ZPF: upstream says an Open Inside failure twice`. `zpf_open_failure_text`
  is the one message both frontends show for an Open, Open Inside, Open
  Inside * or # that fails, once.
- Upgrade check: drop the note when upstream's `OpenItem` no longer shows the
  error after `OpenAsArc_Msg`.

### Several items in a folder named in other letters propose its bytes as letters

- Upstream file: `CPP/7zip/UI/Common/ArchiveName.cpp`
  SHA-256 `e3113444617309197d7bbe74e49c19da1391a990635cbdf465017aef18e0f752`
- Upstream code: for several items `CreateArchiveName` names the archive
  after their folder with `name = dirPrefix.Ptr(slash + 1)`, an `FString`'s
  characters assigned to a `UString`. Off Windows an `FString` holds the
  system's bytes, and that assignment (`UString::operator=(const char *)`,
  `CPP/Common/MyString.cpp`) makes each byte a character: `/work/é/a.txt`
  and `/work/é/b.txt` propose `Ã©`, and an item `é.7z` among them adds no
  number. One item that is not found takes the same line. On Windows both
  strings are wide and the name is right; two lines on, the same function
  converts a name with `fs2us`.
- Port correction:
  `port/patches/CPP/7zip/UI/Common/ArchiveName.cpp.patch`, marker
  `ZPF: upstream reads the folder's bytes as letters`. The hunk converts the
  folder's name as a name is, with upstream's `fs2us`, and upstream's own
  numbering then runs against that text; `zpf_archive_default_name`
  (`port/core/models/naming_zpfm.cpp`) calls `CreateArchiveName` for any
  number of items.
- Upgrade check: drop the hunk if upstream converts the folder's name there.

### Combine reads an unset flag when its first part has gone

- Upstream files: `CPP/7zip/Archive/Common/MultiStream.h`
  SHA-256 `386205840d1b01b9b10472f46c7edb6dd8abbab14790f527932d9ff99c61f14d`;
  `CPP/7zip/UI/FileManager/PanelSplitFile.cpp`
  SHA-256 `9c243a10bc3e4b37def58de0893512502a8464b7b6cd4b184a4b294eb8c73d85`
- Upstream code: `CSplitVolName`'s constructor leaves `IsComplicated` unset;
  only `GetNextName` sets it. `CApp::Combine` reads it when a part's name is
  not found, the first part's too, before any `GetNextName`: a first part
  that has gone since the panel listed it reads an indeterminate value, which
  may send it looking for a name with Linux split's longer suffix.
- Port correction: `port/core/ops/file_parts_zpfm.cpp`, marker
  `ZPF: upstream reads IsComplicated before it is set`. It is set false with
  the name, so a first part that is not there ends the parts ("No data").
- Upgrade check: drop the line when upstream's constructor sets
  `IsComplicated`.

### An archive that does not open loses a translation's own quotes

- Upstream file: `CPP/7zip/UI/FileManager/ExtractCallback.cpp`
  SHA-256 `c3b4e671cc6cf45666ba40cacc9ae3596f4d6d88cfdfb08a29f3268a55dacda9`
- Upstream code: `OpenResult_GUI` words an archive that does not open as
  "Cannot open encrypted archive '{0}'. Wrong password?" or "Cannot open file
  '{0}' as archive" with no name, then replaces every `" ''"` and `"''"` in
  the message with nothing, to take out the quotes the name leaves. A
  translation that writes two apostrophes anywhere else in that message
  loses them too.
- Port correction: `port/core/models/properties_zpfm.cpp`, marker
  `ZPF: upstream strips every "''" of the message`. `open_result_text` takes
  out only the quotes around the missing name, with the space before them,
  a translation's typographic ones too („“, «», « », 「」, “”), which
  upstream's leaves behind empty; for upstream's English the text is
  upstream's.
- Upgrade check: drop the note when upstream takes out only the quotes
  around the name.

## Resolved upstream

### The split handler's GetProperty without COM_TRY (26.06)

- Upstream file: `CPP/7zip/Archive/SplitHandler.cpp`.
- Was: `GetProperty` of the split handler, a `throw()` method, had no
  `COM_TRY`, so running out of memory for the joined file's name, a BSTR
  from `malloc` (opening any `.001`), ended the process. The port contained
  it with upstream's `COM_TRY` (`SplitHandler.cpp.patch`, under "Format
  handlers, streams and coders without COM_TRY").
- Upstream 26.06 rewrote the handler and wraps `GetProperty` in `COM_TRY`;
  the patch is removed.

### Running out of memory while a PPMd file opens read as not an archive (26.06)

- Upstream file: `CPP/7zip/Archive/PpmdHandler.cpp`.
- Was: the PPMd handler's `OpenSeq` caught every exception and returned
  `S_FALSE`, so running out of memory while it opened read as not an
  archive ("no suitable archive format"). The port returned `E_OUTOFMEMORY`
  (`PpmdHandler.cpp.patch`, under "Running out of memory reported as
  another error").
- Upstream 26.06 removes that `catch(...)`; the exception reaches the
  method's `COM_TRY`, which returns `E_OUTOFMEMORY`. The hunk is removed;
  the patch keeps its `COM_TRY` hunks for `GetArchiveProperty` and
  `Extract`.

### A read error during RAR 2.9 to 4 PPMd decoding ends the process (26.06)

- Upstream file: `CPP/7zip/Compress/Rar3Decoder.cpp`.
- Was: the PPMd decoder, which is C, reads its bytes through
  `Wrap_ReadByte` and `Wrap_ReadBits8`, which are `throw()` and read from
  `CInBuffer`, which throws `CInBufferException` when the archive's read
  fails, so a read error ended the process. The port gave the decoder its
  input through a latch on `Code`'s stack that kept the first failed read's
  error and ended the stream there (`Rar3Decoder.cpp.patch`, under "A read
  error in a throw() byte reader ends the process").
- Upstream 26.06 catches the exception in both readers, keeps its error in
  `CByteIn::hresult`, returns 0xFF as past the end of the input (so the
  decoder's end of stream checks stop it), and `Code` returns the error;
  `CInBuffer` marks itself finished before it throws. The latch is
  removed; the patch keeps its out-of-memory hunk (under "Running out of
  memory reported as another error").
