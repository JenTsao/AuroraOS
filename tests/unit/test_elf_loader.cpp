#include <gtest/gtest.h>
#include "../../apps/elf.hpp"
#include "../../apps/elf_loader.hpp"
#include "../../vfs/vfs.hpp"
#include "../../vfs/ramfs.hpp"
#include "../../kernel/mm/page_allocator.hpp"
#include "task.hpp"
#include <stdint.h>
#include <string.h>
#include <vector>

namespace {

constexpr uint32_t kRelocVaddr = 0x20000000u;
constexpr size_t kSegSize = 128;
const char* const kRelocPath = "/reloc_test.elf";

void put_bytes(std::vector<uint8_t>& buf, const void* src, size_t len) {
    const auto* p = static_cast<const uint8_t*>(src);
    buf.insert(buf.end(), p, p + len);
}

void align_vec(std::vector<uint8_t>& buf, size_t alignment) {
    while (buf.size() % alignment != 0) {
        buf.push_back(0);
    }
}

// 按 ARM Thumb-2 BL (T1) 编码规则生成指定 PC 相对偏移（须为偶数）的两个 halfword。
void encode_thumb_bl(int32_t offset_bytes, uint16_t& hw1, uint16_t& hw2) {
    const uint32_t u = static_cast<uint32_t>(offset_bytes) & 0x01FFFFFFu;
    const uint32_t s = (u >> 24) & 1u;
    const uint32_t i1 = (u >> 23) & 1u;
    const uint32_t i2 = (u >> 22) & 1u;
    const uint32_t j1 = ~(i1 ^ s) & 1u;
    const uint32_t j2 = ~(i2 ^ s) & 1u;
    hw1 = static_cast<uint16_t>(0xF000u | (s << 10) | ((u >> 12) & 0x3FFu));
    hw2 = static_cast<uint16_t>(0xD000u | (j1 << 13) | (j2 << 11) | ((u >> 1) & 0x7FFu));
}

// 构造包含 PT_LOAD 段、.symtab/.strtab 与 SHT_REL 的最小合法 ELF32 ARM 映像。
std::vector<uint8_t> build_relocatable_elf(const std::vector<uint8_t>& seg_init,
                                           const std::vector<Elf32_Sym>& defined_syms,
                                           const std::vector<Elf32_Rel>& rels) {
    std::vector<uint8_t> buf(sizeof(Elf32_Ehdr) + sizeof(Elf32_Phdr), 0);

    align_vec(buf, 256);
    const uint32_t seg_offset = static_cast<uint32_t>(buf.size());
    put_bytes(buf, seg_init.data(), seg_init.size());

    align_vec(buf, 4);
    std::vector<Elf32_Sym> syms(defined_syms.size() + 1); // syms[0] = 全零 NULL 符号
    for (size_t i = 0; i < defined_syms.size(); ++i) {
        syms[i + 1] = defined_syms[i];
    }
    const uint32_t symtab_offset = static_cast<uint32_t>(buf.size());
    put_bytes(buf, syms.data(), syms.size() * sizeof(Elf32_Sym));

    align_vec(buf, 4);
    const uint32_t strtab_offset = static_cast<uint32_t>(buf.size());
    const char strtab[4] = {'\0', '\0', '\0', '\0'};
    put_bytes(buf, strtab, sizeof(strtab));

    align_vec(buf, 4);
    const uint32_t rel_offset = static_cast<uint32_t>(buf.size());
    put_bytes(buf, rels.data(), rels.size() * sizeof(Elf32_Rel));

    align_vec(buf, 4);
    const uint32_t shoff = static_cast<uint32_t>(buf.size());
    Elf32_Shdr shdrs[4]{};
    shdrs[1].sh_type = SHT_SYMTAB;
    shdrs[1].sh_offset = symtab_offset;
    shdrs[1].sh_size = static_cast<uint32_t>(syms.size() * sizeof(Elf32_Sym));
    shdrs[1].sh_link = 2; // strtab 位于节头索引 2

    shdrs[2].sh_type = SHT_STRTAB;
    shdrs[2].sh_offset = strtab_offset;
    shdrs[2].sh_size = sizeof(strtab);

    shdrs[3].sh_type = SHT_REL;
    shdrs[3].sh_offset = rel_offset;
    shdrs[3].sh_size = static_cast<uint32_t>(rels.size() * sizeof(Elf32_Rel));
    put_bytes(buf, shdrs, sizeof(shdrs));

    Elf32_Ehdr ehdr{};
    ehdr.e_ident[0] = ELFMAG0;
    ehdr.e_ident[1] = ELFMAG1;
    ehdr.e_ident[2] = ELFMAG2;
    ehdr.e_ident[3] = ELFMAG3;
    ehdr.e_type = 2; // ET_EXEC
    ehdr.e_machine = EM_ARM;
    ehdr.e_version = 1;
    ehdr.e_entry = kRelocVaddr;
    ehdr.e_phoff = sizeof(Elf32_Ehdr);
    ehdr.e_phentsize = sizeof(Elf32_Phdr);
    ehdr.e_phnum = 1;
    ehdr.e_shoff = shoff;
    ehdr.e_shentsize = sizeof(Elf32_Shdr);
    ehdr.e_shnum = 4;
    ehdr.e_shstrndx = 0; // shdrs[0].sh_size == 0，跳过 manifest 节解析

    Elf32_Phdr phdr{};
    phdr.p_type = PT_LOAD;
    phdr.p_offset = seg_offset;
    phdr.p_vaddr = kRelocVaddr;
    phdr.p_paddr = kRelocVaddr;
    phdr.p_filesz = static_cast<uint32_t>(seg_init.size());
    phdr.p_memsz = static_cast<uint32_t>(seg_init.size());
    phdr.p_flags = PF_R | PF_X; // 满足 W^X，不授予 PF_W
    phdr.p_align = 4;

    memcpy(buf.data(), &ehdr, sizeof(ehdr));
    memcpy(buf.data() + sizeof(Elf32_Ehdr), &phdr, sizeof(phdr));
    return buf;
}

class ElfRelocationTest : public ::testing::Test {
protected:
    void SetUp() override {
        VfsManager::instance().init();
        Scheduler::instance().init();
        auroraos::kernel::PageAllocator::instance().init(page_pool_, sizeof(page_pool_));
        ASSERT_TRUE(VfsManager::instance().mount(kRelocPath, &ramfile_));
    }

    void TearDown() override {
        VfsManager::instance().unmount(kRelocPath);
        Scheduler::instance().init();
    }

    // 通过公开入口 ElfLoader::load_and_exec 真实加载并重定位，返回已加载段缓冲指针。
    // 非 AArch64 分支中 loader 将 segment_memory 地址记录在 tcb->memory.pgdir_base。
    const uint8_t* load_segment_via_public_api(const std::vector<uint8_t>& elf_bytes,
                                               TaskControlBlock*& out_tcb) {
        int fd = VfsManager::instance().open(kRelocPath);
        if (fd < 0) {
            return nullptr;
        }
        VfsManager::instance().write(fd, reinterpret_cast<const char*>(elf_bytes.data()),
                                     static_cast<int>(elf_bytes.size()));
        VfsManager::instance().close(fd);

        const bool loaded = ElfLoader::load_and_exec(kRelocPath);
        EXPECT_TRUE(loaded);
        if (!loaded) {
            return nullptr;
        }
        out_tcb = Scheduler::instance().get_task(0);
        if (!out_tcb || out_tcb->memory.pgdir_base == 0) {
            return nullptr;
        }
        return reinterpret_cast<const uint8_t*>(out_tcb->memory.pgdir_base);
    }

    RamFile ramfile_{8192};
    alignas(4096) uint8_t page_pool_[8 * 4096]{};
};

} // namespace

TEST_F(ElfRelocationTest, ThumbCallMath) {
    // 两条真实 Thumb BL 指令占位：一条向高地址跳、一条向低地址跳（负偏移，检验 25 位符号扩展）。
    // 初始编码均为 addend A = 0 的标准 BL：hw1=0xF000, hw2=0xF800。
    std::vector<uint8_t> seg_init(kSegSize);
    for (size_t i = 0; i < kSegSize; ++i) {
        seg_init[i] = static_cast<uint8_t>(0x40 + (i % 0x30)); // 非零哨兵图案
    }
    constexpr uint32_t kBlOff1 = 0x10;
    constexpr uint32_t kBlOff2 = 0x30;
    seg_init[kBlOff1] = 0x00;
    seg_init[kBlOff1 + 1] = 0xF0;
    seg_init[kBlOff1 + 2] = 0x00;
    seg_init[kBlOff1 + 3] = 0xF8;
    seg_init[kBlOff2] = 0x00;
    seg_init[kBlOff2 + 1] = 0xF0;
    seg_init[kBlOff2 + 2] = 0x00;
    seg_init[kBlOff2 + 3] = 0xF8;

    Elf32_Sym sym1{};
    sym1.st_value = kRelocVaddr + 0x60u; // 符号 1 目标（必须在 [min_vaddr, max_vaddr) 内）
    sym1.st_shndx = 1;                   // 非 UNDEF，由段内 st_value 解析 S
    Elf32_Sym sym2{};
    sym2.st_value = kRelocVaddr + 0x04u; // 符号 2 位于 BL2 之前，产生负向跳转
    sym2.st_shndx = 1;

    std::vector<Elf32_Rel> rels(2);
    rels[0].r_offset = kRelocVaddr + kBlOff1;
    rels[0].r_info = ELF32_R_INFO(1, R_ARM_THM_CALL);
    rels[1].r_offset = kRelocVaddr + kBlOff2;
    rels[1].r_info = ELF32_R_INFO(2, R_ARM_THM_CALL);

    TaskControlBlock* tcb = nullptr;
    const uint8_t* loaded_seg =
        load_segment_via_public_api(build_relocatable_elf(seg_init, {sym1, sym2}, rels), tcb);
    ASSERT_NE(loaded_seg, nullptr);

    // 重定位写入的是加载到内存的 segment_memory：S_host = seg_base + (st_value - min_vaddr)，
    // 因此 PC 相对位移 result = (target_vaddr - patch_vaddr) + A（与宿主堆地址无关）。
    const int32_t expected_disp1 = 0x60 - static_cast<int32_t>(kBlOff1); // +0x50 (+80)
    const int32_t expected_disp2 = 0x04 - static_cast<int32_t>(kBlOff2); // -0x2C (-44)

    uint16_t exp_hw1_1 = 0, exp_hw2_1 = 0, exp_hw1_2 = 0, exp_hw2_2 = 0;
    encode_thumb_bl(expected_disp1, exp_hw1_1, exp_hw2_1);
    encode_thumb_bl(expected_disp2, exp_hw1_2, exp_hw2_2);

    // 独立锚点：+0x50 的 Thumb BL 机器码应为 F000 F828。
    ASSERT_EQ(exp_hw1_1, 0xF000u);
    ASSERT_EQ(exp_hw2_1, 0xF828u);

    std::vector<uint8_t> expected_seg = seg_init;
    auto write_hw = [&](size_t off, uint16_t hw) {
        expected_seg[off] = static_cast<uint8_t>(hw & 0xFFu);
        expected_seg[off + 1] = static_cast<uint8_t>((hw >> 8) & 0xFFu);
    };
    write_hw(kBlOff1, exp_hw1_1);
    write_hw(kBlOff1 + 2, exp_hw2_1);
    write_hw(kBlOff2, exp_hw1_2);
    write_hw(kBlOff2 + 2, exp_hw2_2);

    // 逐字节比对整段：既验证 BL 指令机器码被精确改写，也验证未重定位区域零篡改。
    for (size_t i = 0; i < kSegSize; ++i) {
        EXPECT_EQ(loaded_seg[i], expected_seg[i]) << "Mismatch at segment byte offset " << i;
    }

    auroraos::kernel::PageAllocator::instance().free_page(reinterpret_cast<void*>(tcb->memory.stack_base));
}

TEST_F(ElfRelocationTest, Abs32Math) {
    std::vector<uint8_t> seg_init(kSegSize, 0xA5);
    constexpr uint32_t kPatchOff = 0x20; // 4 字节对齐，避免宿主 uint32_t* 非对齐写
    // 初始 32 位加数 A = 0x10（小端）。
    seg_init[kPatchOff] = 0x10;
    seg_init[kPatchOff + 1] = 0x00;
    seg_init[kPatchOff + 2] = 0x00;
    seg_init[kPatchOff + 3] = 0x00;

    Elf32_Sym sym{};
    sym.st_value = kRelocVaddr + 0x50u; // 目标符号虚拟地址
    sym.st_shndx = 1;

    Elf32_Rel rel{};
    rel.r_offset = kRelocVaddr + kPatchOff;
    rel.r_info = ELF32_R_INFO(1, R_ARM_ABS32);

    TaskControlBlock* tcb = nullptr;
    const uint8_t* loaded_seg =
        load_segment_via_public_api(build_relocatable_elf(seg_init, {sym}, {rel}), tcb);
    ASSERT_NE(loaded_seg, nullptr);

    // 实现执行 *(uint32_t*)P = S + A，其中 S = segment_memory + 0x50（重定位后的运行地址）。
    const uintptr_t expected_value =
        static_cast<uintptr_t>(tcb->memory.pgdir_base) + 0x50u + 0x10u;
    uint32_t actual_value = 0;
    memcpy(&actual_value, loaded_seg + kPatchOff, sizeof(actual_value));
    const uint32_t expected_u32 = static_cast<uint32_t>(expected_value);
    EXPECT_EQ(actual_value, expected_u32);

    // 相邻哨兵字节未被重定位越界覆盖。
    std::vector<uint8_t> expected_seg = seg_init;
    memcpy(expected_seg.data() + kPatchOff, &expected_u32, sizeof(expected_u32));
    for (size_t i = 0; i < kSegSize; ++i) {
        EXPECT_EQ(loaded_seg[i], expected_seg[i]) << "Unrelocated byte modified at offset " << i;
    }

    auroraos::kernel::PageAllocator::instance().free_page(reinterpret_cast<void*>(tcb->memory.stack_base));
}

TEST(ElfSecurityTest, RejectWritableAndExecutableSegment) {
    // 1. Initialize VFS with RamFile
    VfsManager::instance().init();
    static RamFile ramfile(4096);
    const char* filepath = "/app.elf";
    VfsManager::instance().mount(filepath, &ramfile);

    // 2. Build a synthetic ELF binary with a segment having PF_W | PF_X
    Elf32_Ehdr ehdr;
    memset(&ehdr, 0, sizeof(ehdr));
    ehdr.e_ident[0] = ELFMAG0;
    ehdr.e_ident[1] = ELFMAG1;
    ehdr.e_ident[2] = ELFMAG2;
    ehdr.e_ident[3] = ELFMAG3;
    ehdr.e_type = 2; // ET_EXEC
    ehdr.e_machine = EM_ARM;
    ehdr.e_version = 1;
    ehdr.e_entry = 0x20000000;
    ehdr.e_phoff = sizeof(Elf32_Ehdr);
    ehdr.e_phentsize = sizeof(Elf32_Phdr);
    ehdr.e_phnum = 1;

    Elf32_Phdr phdr;
    memset(&phdr, 0, sizeof(phdr));
    phdr.p_type = PT_LOAD;
    phdr.p_offset = sizeof(Elf32_Ehdr) + sizeof(Elf32_Phdr);
    phdr.p_vaddr = 0x20000000;
    phdr.p_paddr = 0x20000000;
    phdr.p_filesz = 64;
    phdr.p_memsz = 64;
    phdr.p_flags = PF_W | PF_X | PF_R; // MALICIOUS: Violates W^X policy
    phdr.p_align = 4;

    uint8_t payload[64] = {0};

    int fd = VfsManager::instance().open(filepath);
    ASSERT_GE(fd, 0);
    VfsManager::instance().write(fd, reinterpret_cast<const char*>(&ehdr), sizeof(ehdr));
    VfsManager::instance().write(fd, reinterpret_cast<const char*>(&phdr), sizeof(phdr));
    VfsManager::instance().write(fd, reinterpret_cast<const char*>(payload), sizeof(payload));
    VfsManager::instance().close(fd);

    // 3. ElfLoader must detect W^X violation and safely reject loading
    bool loaded = ElfLoader::load_and_exec(filepath);
    EXPECT_FALSE(loaded);
}

