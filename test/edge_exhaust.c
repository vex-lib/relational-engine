#include "vex.h"
#include "test/edge_exhaust.h"
#include "test/edge_matrix_vectors.h"
#include "nio/mem.h"
#include "primitive/vex-string.h"
#include "primitive/varchar.h"
#include "reactive/reactive.h"
#include "io/file/file.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#if !defined(VEX_PLATFORM_WINDOWS_X86_64) && !defined(VEX_PLATFORM_WINDOWS_ARM64)
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

;;DEFINITION
/**
 * ============================================================================
 * DEFINITION: ReEdgeExhaust
 * ============================================================================
 * 4-tier (2 + e)^k combinatorial exhaustion, poison-value, seeded chaos, and
 * CVE memory-fault verification harness for vex/re (Re_arena, slab/span
 * allocator, reactive values, string, varchar, and file IO).
 * ============================================================================
 */

;;OVERVIEW
/**
 * ============================================================================
 * MODULE: ReEdgeExhaust (vex/re/test/edge_exhaust.c)
 * ============================================================================
 * --FUNCTIONS----------------------------
 * public   ReEdgeExhaust_runAll(...)      executes all 4 exhaustion tiers
 * private  reEdgeRandU32(...)             deterministic xorshift64 PRNG
 * private  reEdgeOnChange(...)            reactive change probe callback
 * private  reEdgeRunVector(...)           verifies one 6-axis feature vector
 * private  reEdgeTestPoisonSweeps()       runs Tier 2 domain poison sweeps
 * private  reEdgeAssertAbortWithTip(...)  fork() SIGABRT + tip: CVE death test
 * private  reEdgeTestCveProbes()          runs Tier 4 CVE memory-fault probes
 * private  reEdgeParseSeed(...)           parses --edge-seed CLI override
 * ============================================================================
 */

static u32 s_reEdgeHookHits = 0u;

/**
 * Deterministic xorshift64* PRNG for reproducible Tier 3 chaos sampling.
 * @param state pointer to 64-bit PRNG state
 * @return next 32-bit pseudorandom value
 */
static u32 reEdgeRandU32(u64 *state)
{
    u64 x = *state;

    if(x == 0u)
        x = 0x9E3779B97F4A7C15ull;

    x ^= x >> 12;
    x ^= x << 25;
    x ^= x >> 27;
    *state = x;

    return (u32) ((x * 0x2545F4914F6CDD1Dull) >> 32);
}

/**
 * Reactive change listener used by Tier 1 and Tier 3 reactive probes.
 * @param value newly committed value
 */
static fn reEdgeOnChange(u32 value)
{
    (discard) value;
    s_reEdgeHookHits = s_reEdgeHookHits + 1u;
}

/**
 * Executes one 6-axis combinatorial vector across allocator, free policy,
 * reactive state, string, varchar, and file IO.
 * @param allocM    alloc_kind state index (0..4)
 * @param freeM     free_op state index (0..5)
 * @param reactM    reactive_op state index (0..4)
 * @param strM      string_val state index (0..4)
 * @param vchM      varchar_limit state index (0..3)
 * @param ioM       io_mode state index (0..4)
 * @return true when all invariants hold
 */
static bool reEdgeRunVector(u8 allocM, u8 freeM, u8 reactM, u8 strM, u8 vchM, u8 ioM)
{
    MemoryArena *arena = MemoryArena_pages(4u);
    if(!arena)
        return false;

    MemoryArena *other = MemoryArena_pages(2u);
    if(!other)
    {
        MemoryArena_destroy(arena);
        return false;
    }

    any blk = nullptr;
    if(allocM == 0u)
        blk = MemoryArena_alloc(arena, 0x101u, 48u);
    else if(allocM == 1u)
        blk = MemoryArena_alloc(arena, 0x102u, 4096u);
    else if(allocM == 2u)
        blk = MemoryArena_alloc(arena, 0x103u, 0u);
    else if(allocM == 3u)
    {
        if(MemoryArena_alloc(arena, 0x104u, (bytes) UINT32_MAX + 1u) != nullptr)
        {
            MemoryArena_destroy(other);
            MemoryArena_destroy(arena);
            return false;
        }
        blk = MemoryArena_alloc(arena, 0x104u, 64u);
    }
    else
    {
        if(MemoryArena_alloc(arena, 0x105u, 16u * MEMORY_PAGE_SIZE) != nullptr)
        {
            MemoryArena_destroy(other);
            MemoryArena_destroy(arena);
            return false;
        }
        blk = MemoryArena_alloc(arena, 0x105u, 64u);
    }

    if(!blk)
    {
        MemoryArena_destroy(other);
        MemoryArena_destroy(arena);
        return false;
    }

    any anchor = MemoryArena_alloc(arena, 0x106u, 32u);
    if(!anchor)
    {
        MemoryArena_destroy(other);
        MemoryArena_destroy(arena);
        return false;
    }

    bool ok = true;

    if(freeM == 1u)
    {
        if(!MemoryArena_free(arena, blk) || !Memory_isFreed(blk))
            ok = false;
        blk = nullptr;
    }
    else if(freeM == 2u)
    {
        if(!MemoryArena_free(arena, blk))
            ok = false;
        Memory_setFaultPolicy(MEMORY_FAULT_RETURN_FALSE);
        bool dup = MemoryArena_free(arena, blk);
        Memory_setFaultPolicy(MEMORY_FAULT_ABORT);
        if(dup)
            ok = false;
        blk = nullptr;
    }
    else if(freeM == 3u)
    {
        Memory_setFaultPolicy(MEMORY_FAULT_RETURN_FALSE);
        bool sent = MemoryArena_free(arena, FREED);
        Memory_setFaultPolicy(MEMORY_FAULT_ABORT);
        if(sent)
            ok = false;
    }
    else if(freeM == 4u)
    {
        Memory_setFaultPolicy(MEMORY_FAULT_RETURN_FALSE);
        bool interior = MemoryArena_free(arena, (u8*) anchor + 8u);
        Memory_setFaultPolicy(MEMORY_FAULT_ABORT);
        if(interior)
            ok = false;
    }
    else if(freeM == 5u)
    {
        Memory_setFaultPolicy(MEMORY_FAULT_RETURN_FALSE);
        bool wrong = MemoryArena_free(other, anchor);
        Memory_setFaultPolicy(MEMORY_FAULT_ABORT);
        if(wrong)
            ok = false;
    }

    if(ok && reactM > 0u)
    {
        s_reEdgeHookHits = 0u;
        ru32 *rv = ru32_in(arena, 10u);
        if(!rv)
            ok = false;
        else
        {
            if(reactM == 1u)
            {
                (discard) ronChange(rv, reEdgeOnChange);
                if(!rset(rv, 20u) || s_reEdgeHookHits != 1u || rget(rv) != 20u)
                    ok = false;
            }
            else if(reactM == 2u)
            {
                (discard) ronChange(rv, reEdgeOnChange);
                if(rset(rv, 10u) || s_reEdgeHookHits != 0u)
                    ok = false;
            }
            else if(reactM == 3u)
            {
                (discard) ronChange(rv, reEdgeOnChange);
                runhook(rv, reEdgeOnChange);
                if(!rset(rv, 30u) || s_reEdgeHookHits != 0u)
                    ok = false;
            }
            else
            {
                rfree(rv);
                rv = nullptr;
            }
            if(rv)
                rfree(rv);
        }
    }

    if(ok)
    {
        if(strM == 0u)
        {
            string s = string("");
            if(!s || string_length(s) != 0u)
                ok = false;
            string_free(s);
        }
        else if(strM == 1u)
        {
            string s = string("vexgraph_re");
            if(!s || !string_equals(s, "vexgraph_re"))
                ok = false;
            string_free(s);
        }
        else if(strM == 2u)
        {
            if(string_length(nullptr) != 0u || string_equals(nullptr, "x"))
                ok = false;
        }
        else if(strM == 3u)
        {
            string bad = string("\xFF\xFE\xC0\xAF");
            if(!bad || string_length(bad) != 4u)
                ok = false;
            string_free(bad);
        }
        else
        {
            utf8 big[4096];
            memset(big, 'R', sizeof(big) - 1u);
            big[sizeof(big) - 1u] = '\0';
            string s = string(big);
            if(!s || string_length(s) != 4095u)
                ok = false;
            string_free(s);
        }
    }

    if(ok)
    {
        if(vchM == 0u)
        {
            varchar v = varchar(0u);
            if(!v || varchar_limit(v) != 0u)
                ok = false;
            varchar_free(v);
        }
        else if(vchM == 1u)
        {
            varchar v = varchar(4u, "abcd");
            if(!v || varchar_length(v) != 4u)
                ok = false;
            varchar_free(v);
        }
        else if(vchM == 2u)
        {
            if(varchar(3u, "abcd") != nullptr)
                ok = false;
        }
        else
        {
            varchar v8 = varchar(8u, "hello", FORMAT_UTF8);
            varchar v16 = v8 ? varchar_convert(v8, FORMAT_UTF16) : nullptr;
            if(!v8 || !v16 || !varchar_equalsCodePoints(v8, v16))
                ok = false;
            varchar_free(v16);
            varchar_free(v8);
        }
    }

    if(ok && ioM > 0u)
    {
        if(ioM == 1u)
        {
            string p = "/tmp/vex_re_edge_io.tmp";
            File f = File_open(p, FILE_MODE_WRITE | FILE_MODE_CREATE | FILE_MODE_TRUNCATE);
            if(!f.pointer || File_write(f, "re", 2) != 2 || !File_close(f))
                ok = false;
            (discard) File_delete(p);
        }
        else if(ioM == 2u)
        {
            if(File_open(nullptr, FILE_MODE_READ).pointer != nullptr || File_exists(nullptr))
                ok = false;
        }
        else if(ioM == 3u)
        {
            if(File_seek(File_zero(), -1))
                ok = false;
        }
        else
        {
            if(File_open("/nonexistent/vex_re_edge_missing.bin", FILE_MODE_READ).pointer != nullptr)
                ok = false;
        }
    }

    if(blk)
        (discard) MemoryArena_free(arena, blk);

    (discard) MemoryArena_free(arena, anchor);
    MemoryArena_destroy(other);
    MemoryArena_destroy(arena);

    return ok;
}

/**
 * Executes Tier 2 poison-value sweeps across string, varchar, and allocator bounds.
 * @return true when all poison checks pass
 */
static bool reEdgeTestPoisonSweeps()
{
    if(MemoryArena_alloc(nullptr, 1u, 64u) != nullptr)
        return false;

    if(MemoryArena_alloc(Re_arena(), 1u, (bytes) UINT32_MAX + 1u) != nullptr)
        return false;

    if(MemoryArena_alloc(Re_arena(), 1u, SIZE_MAX) != nullptr)
        return false;

    if(string_compare(nullptr, nullptr) != 0)
        return false;

    if(string_indexOf(nullptr, "a") != SIZE_MAX)
        return false;

    if(string_contains("abc", nullptr))
        return false;

    _Alignas(8) utf8 buf[64];
    if(varchar_initUtf8Into(buf, sizeof(buf), 2u, "toolong", 7u, FORMAT_UTF8) != nullptr)
        return false;

    if(varchar_initUtf8Into(nullptr, sizeof(buf), 4u, "ab", 2u, FORMAT_UTF8) != nullptr)
        return false;

    return true;
}

/**
 * Forks a child under default MEMORY_FAULT_ABORT to verify double-free or
 * FREED sentinel misuse emits FATAL MEMORY FAULT + tip: and dies with SIGABRT.
 * @param useFreedSentinel true to free FREED sentinel, false to double-free block
 * @return true when child terminates with SIGABRT and expected diagnostics
 */
static bool reEdgeAssertAbortWithTip(bool useFreedSentinel)
{
#if defined(VEX_PLATFORM_WINDOWS_X86_64) || defined(VEX_PLATFORM_WINDOWS_ARM64)
    (discard) useFreedSentinel;
    return true;
#else
    i32 pipeFd[2] = { -1, -1 };
    if(pipe(pipeFd) != 0)
        return false;

    pid_t pid = fork();
    if(pid < 0)
    {
        close(pipeFd[0]);
        close(pipeFd[1]);
        return false;
    }

    if(pid == 0)
    {
        close(pipeFd[0]);
        (discard) dup2(pipeFd[1], STDERR_FILENO);
        close(pipeFd[1]);
        Memory_setFaultPolicy(MEMORY_FAULT_ABORT);

        if(useFreedSentinel)
        {
            (discard) MemoryArena_free(Re_arena(), FREED);
            _exit(0);
        }

        any blk = MemoryArena_alloc(Re_arena(), 0x201u, 64u);
        any keep = MemoryArena_alloc(Re_arena(), 0x201u, 64u);
        (discard) keep;
        (discard) MemoryArena_free(Re_arena(), blk);
        (discard) MemoryArena_free(Re_arena(), blk);
        _exit(0);
    }

    close(pipeFd[1]);

    utf8 dump[4096];
    memset(dump, 0, sizeof(dump));
    bytes total = 0u;

    while(total + 1u < sizeof(dump))
    {
        i64 n = (i64) read(pipeFd[0], dump + total, sizeof(dump) - 1u - total);
        if(n <= 0)
            break;
        total += (bytes) n;
    }

    close(pipeFd[0]);

    i32 status = 0;
    if(waitpid(pid, &status, 0) != pid)
        return false;

    if(!WIFSIGNALED(status) || WTERMSIG(status) != SIGABRT)
        return false;

    return string_contains(dump, "FATAL MEMORY FAULT")
        && string_contains(dump, "double-free")
        && string_contains(dump, "tip:");
#endif
}

/**
 * Executes Tier 4 CVE memory-fault probes on Re_arena.
 * @return true when death tests, UAF checks, and scoped fault policy pass
 */
static bool reEdgeTestCveProbes()
{
    if(Memory_faultPolicy() != MEMORY_FAULT_ABORT)
        return false;

    if(!reEdgeAssertAbortWithTip(false) || !reEdgeAssertAbortWithTip(true))
        return false;

    any blk = MemoryArena_alloc(Re_arena(), 0x202u, 64u);
    any anchor = MemoryArena_alloc(Re_arena(), 0x202u, 64u);
    if(!blk || !anchor)
    {
        (discard) MemoryArena_free(Re_arena(), blk);
        (discard) MemoryArena_free(Re_arena(), anchor);
        return false;
    }

    if(!MemoryArena_free(Re_arena(), blk))
        return false;

    if(!Memory_isFreed(blk))
        return false;

    if(Memory_safeHeader(blk) != nullptr || Memory_type(blk) != 0u || Memory_length(blk) != 0u)
        return false;

    if(Memory_realloc(blk, 128u) != nullptr)
        return false;

    Memory_setFaultPolicy(MEMORY_FAULT_RETURN_FALSE);
    bool dfBlk = MemoryArena_free(Re_arena(), blk);
    bool dfSent = MemoryArena_free(Re_arena(), FREED);
    Memory_setFaultPolicy(MEMORY_FAULT_ABORT);

    if(dfBlk || dfSent || Memory_faultPolicy() != MEMORY_FAULT_ABORT)
        return false;

    if(!MemoryArena_free(Re_arena(), anchor))
        return false;

    return true;
}

/**
 * Runs all 4 exhaustion tiers for vex/re.
 * @param seed deterministic PRNG seed for Tier 3 chaos sampling
 * @return true on pass
 */
bool ReEdgeExhaust_runAll(u64 seed)
{
    if(!Memory_init(0u))
        return false;

    for(u32 mask = 0u; mask < 64u; mask++)
    {
        u8 a0 = (u8) ((mask >> 0u) & 1u);
        u8 a1 = (u8) ((mask >> 1u) & 1u);
        u8 a2 = (u8) ((mask >> 2u) & 1u);
        u8 a3 = (u8) ((mask >> 3u) & 1u);
        u8 a4 = (u8) ((mask >> 4u) & 1u);
        u8 a5 = (u8) ((mask >> 5u) & 1u);
        if(!reEdgeRunVector(a0, a1, a2, a3, a4, a5))
        {
            fprint(stderr, "ReEdgeExhaust: FAIL 2^6 mask=", mask);
            return false;
        }
    }

    for(u32 i = 0u; i < EDGE_RE_PAIRWISE_COUNT; i++)
    {
        ReEdgeVector v = g_reEdgePairwise[i];
        if(!reEdgeRunVector(v.allocKindMode, v.freeOpMode, v.reactiveOpMode,
                            v.stringValMode, v.varcharLimitMode, v.ioModeMode))
        {
            fprint(stderr, "ReEdgeExhaust: FAIL pairwise idx=", i);
            return false;
        }
    }

    if(!reEdgeTestPoisonSweeps())
    {
        fprint(stderr, "ReEdgeExhaust: FAIL poison sweeps");
        return false;
    }

    u64 prng = seed;
    for(u32 i = 0u; i < 64u; i++)
    {
        u8 a0 = (u8) (reEdgeRandU32(&prng) % 5u);
        u8 a1 = (u8) (reEdgeRandU32(&prng) % 6u);
        u8 a2 = (u8) (reEdgeRandU32(&prng) % 5u);
        u8 a3 = (u8) (reEdgeRandU32(&prng) % 5u);
        u8 a4 = (u8) (reEdgeRandU32(&prng) % 4u);
        u8 a5 = (u8) (reEdgeRandU32(&prng) % 5u);
        if(!reEdgeRunVector(a0, a1, a2, a3, a4, a5))
        {
            fprint(stderr, "ReEdgeExhaust: FAIL chaos seed=", seed, " iter=", i);
            return false;
        }
    }

    if(!reEdgeTestCveProbes())
    {
        fprint(stderr, "ReEdgeExhaust: FAIL CVE probes");
        return false;
    }

    return true;
}

#if defined(EDGE_EXHAUST_STANDALONE)
/**
 * Parses --edge-seed <u64> from command line arguments.
 * @param argc argument count
 * @param argv argument vector
 * @return parsed seed or default seed
 */
static u64 reEdgeParseSeed(i32 argc, utf8 **argv)
{
    u64 seed = 20261126ull;

    for(i32 i = 1; i + 1 < argc; i++)
    {
        if(string_equals(argv[i], "--edge-seed"))
            seed = (u64) strtoull(argv[i + 1], nullptr, 10);
    }

    return seed;
}

/**
 * Standalone entry point for vex/re edge exhaustion harness.
 * @param argc argument count
 * @param argv argument vector
 * @return 0 on pass, 1 on failure
 */
i32 main(i32 argc, utf8 **argv)
{
    u64 seed = reEdgeParseSeed(argc, argv);

    if(!ReEdgeExhaust_runAll(seed))
        return 1;

    print("re edge_exhaust: PASS (seed=", seed, ")");
    return 0;
}
#endif
