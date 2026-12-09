#include "vitabru/armv7/cpu.hpp"
#include "vitabru/armv7/memory.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace vitabru::armv7;
namespace {
struct TestFailure : std::runtime_error { using std::runtime_error::runtime_error; };
#define REQUIRE(x) do { if (!(x)) throw TestFailure(std::string("requirement failed: ") + #x + " at " + __FILE__ + ":" + std::to_string(__LINE__)); } while (false)
void put(AddressSpace& memory, std::uint32_t address, std::uint32_t opcode) {
    memory.write32(address, opcode);
}

void test_register_aliases_and_vfp_d16_bounds() {
    AddressSpace memory; memory.map(0U, 0x2000U, AddressSpace::ReadWriteExecute);
    Armv7Cpu cpu(memory);
    cpu.set_vfp_double_register(15U, 0x1122334455667788ULL);
    REQUIRE(cpu.neon_double_register(15U) == 0x1122334455667788ULL);
    REQUIRE(cpu.vfp_single_register(30U) == 0x55667788U);
    REQUIRE(cpu.vfp_single_register(31U) == 0x11223344U);

    cpu.set_neon_double_register(16U, 0xAABBCCDDEEFF0011ULL);
    REQUIRE(cpu.neon_double_register(16U) == 0xAABBCCDDEEFF0011ULL);
    REQUIRE(cpu.neon_quad_register(8U)[0] == 0xEEFF0011U);
    REQUIRE(cpu.neon_quad_register(8U)[1] == 0xAABBCCDDU);

    cpu.set_neon_quad_register(7U, Armv7Cpu::NeonQuadRegister{
        0x01020304U, 0x11121314U, 0x21222324U, 0x31323334U
    });
    REQUIRE(cpu.neon_double_register(14U) == 0x1112131401020304ULL);
    REQUIRE(cpu.neon_double_register(15U) == 0x3132333421222324ULL);

    bool rejected = false;
    try { (void)cpu.vfp_double_register(16U); }
    catch (const std::out_of_range&) { rejected = true; }
    REQUIRE(rejected);
    rejected = false;
    try { (void)cpu.vfp_single_register(32U); }
    catch (const std::out_of_range&) { rejected = true; }
    REQUIRE(rejected);

    cpu.reset();
    REQUIRE((cpu.neon_quad_register(7U) == Armv7Cpu::NeonQuadRegister{}));
    REQUIRE(cpu.neon_double_register(16U) == 0U);
}

void test_integer_add_sub_multiply_and_compare_lanes() {
    AddressSpace memory; memory.map(0U, 0x2000U, AddressSpace::ReadWriteExecute);
    put(memory, 0x00U, 0xF2020844U); // VADD.I8 Q0,Q1,Q2
    put(memory, 0x04U, 0xF328684AU); // VSUB.I32 Q3,Q4,Q5
    put(memory, 0x08U, 0xF21EC970U); // VMUL.I16 Q6,Q7,Q8
    put(memory, 0x0CU, 0xF3042856U); // VCEQ.I8 Q1,Q2,Q3

    Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
    cpu.set_neon_quad_register(1U, Armv7Cpu::NeonQuadRegister{
        0x030201FFU, 0x07060504U, 0x0B0A0908U, 0x0F0E0D0CU
    });
    cpu.set_neon_quad_register(2U, Armv7Cpu::NeonQuadRegister{
        0x01020301U, 0x01020304U, 0x01020304U, 0x01020304U
    });
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(0U) == Armv7Cpu::NeonQuadRegister{
        0x04040400U, 0x08080808U, 0x0C0C0C0CU, 0x10101010U
    }));

    cpu.set_neon_quad_register(4U, Armv7Cpu::NeonQuadRegister{10U,20U,30U,40U});
    cpu.set_neon_quad_register(5U, Armv7Cpu::NeonQuadRegister{1U,2U,3U,4U});
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(3U) == Armv7Cpu::NeonQuadRegister{9U,18U,27U,36U}));

    cpu.set_neon_quad_register(7U, Armv7Cpu::NeonQuadRegister{
        0x00040003U,0x00020001U,0x00060005U,0x00080007U
    });
    cpu.set_neon_quad_register(8U, Armv7Cpu::NeonQuadRegister{
        0x00040003U,0x00020001U,0x00060005U,0x00080007U
    });
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(6U) == Armv7Cpu::NeonQuadRegister{
        0x00100009U,0x00040001U,0x00240019U,0x00400031U
    }));

    cpu.set_neon_quad_register(2U, Armv7Cpu::NeonQuadRegister{
        0x01020301U,0x01020304U,0x01020304U,0x01020304U
    });
    cpu.set_neon_quad_register(3U, Armv7Cpu::NeonQuadRegister{
        0x01020301U,0x01020304U,0x01020304U,0x01020304U
    });
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(1U) == Armv7Cpu::NeonQuadRegister{
        0xFFFFFFFFU,0xFFFFFFFFU,0xFFFFFFFFU,0xFFFFFFFFU
    }));
}

void test_vrev_vext_and_vdup_lane_operations() {
    AddressSpace memory; memory.map(0U, 0x2000U, AddressSpace::ReadWriteExecute);
    put(memory, 0x00U, 0xF3B04146U); // VREV16.8 Q2,Q3
    put(memory, 0x04U, 0xF2BEC360U); // VEXT.8 Q6,Q7,Q8,#3
    put(memory, 0x08U, 0xF3F52C4AU); // VDUP.8 Q9,D10[2]

    Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
    cpu.set_neon_quad_register(3U, Armv7Cpu::NeonQuadRegister{
        0x03020100U,0x07060504U,0x0B0A0908U,0x0F0E0D0CU
    });
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(2U) == Armv7Cpu::NeonQuadRegister{
        0x02030001U,0x06070405U,0x0A0B0809U,0x0E0F0C0DU
    }));

    cpu.set_neon_quad_register(7U, Armv7Cpu::NeonQuadRegister{
        0x03020100U,0x07060504U,0x0B0A0908U,0x0F0E0D0CU
    });
    cpu.set_neon_quad_register(8U, Armv7Cpu::NeonQuadRegister{
        0x13121110U,0x17161514U,0x1B1A1918U,0x1F1E1D1CU
    });
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(6U) == Armv7Cpu::NeonQuadRegister{
        0x06050403U,0x0A090807U,0x0E0D0C0BU,0x1211100FU
    }));

    cpu.set_neon_double_register(10U, 0x0706050403020100ULL);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(9U) == Armv7Cpu::NeonQuadRegister{
        0x02020202U,0x02020202U,0x02020202U,0x02020202U
    }));
}

void test_high_d_registers_and_lane_width_variants() {
    AddressSpace memory; memory.map(0U,0x2000U,AddressSpace::ReadWriteExecute);
    put(memory,0x00U,0xF3B04085U); // VREV32.8 D4,D5
    put(memory,0x04U,0xF3B0804AU); // VREV64.8 Q4,Q5
    put(memory,0x08U,0xF3B6BC0CU); // VDUP.16 D11,D12[1]
    put(memory,0x0CU,0xF3BCEC2EU); // VDUP.32 D14,D30[1]
    Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);

    cpu.set_neon_double_register(5U,0x0706050403020100ULL);
    REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.neon_double_register(4U)==0x0405060700010203ULL);

    cpu.set_neon_quad_register(5U,Armv7Cpu::NeonQuadRegister{
        0x03020100U,0x07060504U,0x0B0A0908U,0x0F0E0D0CU
    });
    REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE((cpu.neon_quad_register(4U)==Armv7Cpu::NeonQuadRegister{
        0x04050607U,0x00010203U,0x0C0D0E0FU,0x08090A0BU
    }));

    cpu.set_neon_double_register(12U,0x0706050403020100ULL);
    REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.neon_double_register(11U)==0x0302030203020302ULL);

    cpu.set_neon_double_register(30U,0x0706050403020100ULL);
    REQUIRE(cpu.step().status==StepStatus::Executed);
    REQUIRE(cpu.neon_double_register(14U)==0x0706050407060504ULL);
}

void test_vld1_vst1_d_register_transfer() {
    AddressSpace memory; memory.map(0U, 0x2000U, AddressSpace::ReadWriteExecute);
    put(memory, 0x00U, 0xF400070FU); // VST1.8 {D0},[R0]
    put(memory, 0x04U, 0xF421170FU); // VLD1.8 {D1},[R1]
    put(memory, 0x08U, 0xF4004A0FU); // VST1.8 {D4,D5},[R0]
    put(memory, 0x0CU, 0xF4216A0FU); // VLD1.8 {D6,D7},[R1]
    Armv7Cpu cpu(memory); cpu.set_fpexc_enabled(true);
    cpu.set_register(0U,0x100U); cpu.set_register(1U,0x100U);
    cpu.set_neon_double_register(0U,0x1122334455667788ULL);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(memory.read32(0x100U) == 0x55667788U);
    REQUIRE(memory.read32(0x104U) == 0x11223344U);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.neon_double_register(1U) == 0x1122334455667788ULL);

    cpu.set_register(0U,0x120U); cpu.set_register(1U,0x120U);
    cpu.set_neon_double_register(4U,0x1122334455667788ULL);
    cpu.set_neon_double_register(5U,0x99AABBCCDDEEFF00ULL);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(memory.read32(0x120U)==0x55667788U);
    REQUIRE(memory.read32(0x124U)==0x11223344U);
    REQUIRE(memory.read32(0x128U)==0xDDEEFF00U);
    REQUIRE(memory.read32(0x12CU)==0x99AABBCCU);
    REQUIRE(cpu.step().status == StepStatus::Executed);
    REQUIRE(cpu.neon_double_register(6U)==0x1122334455667788ULL);
    REQUIRE(cpu.neon_double_register(7U)==0x99AABBCCDDEEFF00ULL);
}

void test_feature_and_fpexc_gating() {
    AddressSpace memory; memory.map(0U,0x2000U,AddressSpace::ReadWriteExecute);
    put(memory,0x00U,0xF2020844U);
    Armv7Cpu no_fpexc(memory);
    REQUIRE(no_fpexc.step().exception == CpuException::UndefinedInstruction);
    CpuConfig config; config.enable_neon = false;
    Armv7Cpu no_neon(memory,config); no_neon.set_fpexc_enabled(true);
    REQUIRE(no_neon.step().exception == CpuException::UndefinedInstruction);
}
}
int main() {
    const std::vector<std::pair<const char*,void(*)()>> tests{
        {"NEON register aliases and VFP D16 bounds",test_register_aliases_and_vfp_d16_bounds},
        {"NEON integer SIMD lane operations",test_integer_add_sub_multiply_and_compare_lanes},
        {"NEON VREV, VEXT and VDUP lane operations",test_vrev_vext_and_vdup_lane_operations},
        {"NEON high D registers and 16/32-bit lane variants",test_high_d_registers_and_lane_width_variants},
        {"NEON VLD1/VST1 D-register transfers",test_vld1_vst1_d_register_transfer},
        {"NEON feature and FPEXC gating",test_feature_and_fpexc_gating},
    };
    unsigned passed=0U;
    for(const auto& [name,test]:tests){
        try{test();++passed;std::cout<<"[PASS] "<<name<<'\n';}
        catch(const std::exception& e){std::cerr<<"[FAIL] "<<name<<": "<<e.what()<<'\n';return 1;}
    }
    std::cout<<passed<<"/"<<tests.size()<<" tests passed\n";
    return 0;
}
