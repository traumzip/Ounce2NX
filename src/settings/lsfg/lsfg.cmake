# Frame generation's shader builder in the settings app: the shader
# converter of lsfg-deko3d (third_party/lsfg-deko3d), SPIRV-Cross and
# Ounce2NX's uam, so the console turns the player's own Lossless.dll into
# the shaders the runtime loads (o2n/fg.h). uam's source is the checkout
# scripts/build-shader-tools.sh makes (external/uam-src, with Ounce2NX's
# patch), SPIRV-Cross's the one it fetches (external/spirv-cross-src).
# Without them the app is built without the builder and says so.

set(O2N_UAM_SRC "${O2N_ROOT}/external/uam-src" CACHE PATH "uam checkout (scripts/build-shader-tools.sh)")
set(O2N_SPIRV_CROSS_SRC "${O2N_ROOT}/external/spirv-cross-src" CACHE PATH "SPIRV-Cross checkout")
set(O2N_LSFG_BUILDER OFF)
if(EXISTS "${O2N_UAM_SRC}/source/compiler_iface.cpp" AND EXISTS "${O2N_SPIRV_CROSS_SRC}/spirv_glsl.cpp")
    set(O2N_LSFG_BUILDER ON)
else()
    message(WARNING "No uam or SPIRV-Cross checkout under external/: the settings app is built "
        "without frame generation's shader builder (run scripts/build-shader-tools.sh --uam-only)")
endif()

if(O2N_LSFG_BUILDER)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    find_program(O2N_BISON bison REQUIRED)
    find_program(O2N_FLEX flex REQUIRED)
    set(_gen "${CMAKE_BINARY_DIR}/uam-gen")
    set(_glsl "${O2N_UAM_SRC}/mesa-imported/glsl")
    file(MAKE_DIRECTORY "${_gen}/glsl/glcpp")
    add_custom_command(OUTPUT "${_gen}/glsl/glsl_parser.cpp" "${_gen}/glsl/glsl_parser.h"
        COMMAND "${O2N_BISON}" -o "${_gen}/glsl/glsl_parser.cpp" -p _mesa_glsl_
                "--defines=${_gen}/glsl/glsl_parser.h" "${_glsl}/glsl_parser.yy"
        DEPENDS "${_glsl}/glsl_parser.yy")
    add_custom_command(OUTPUT "${_gen}/glsl/glsl_lexer.cpp"
        COMMAND "${O2N_FLEX}" -o "${_gen}/glsl/glsl_lexer.cpp" "${_glsl}/glsl_lexer.ll"
        DEPENDS "${_glsl}/glsl_lexer.ll")
    add_custom_command(OUTPUT "${_gen}/glsl/glcpp/glcpp-parse.c" "${_gen}/glsl/glcpp/glcpp-parse.h"
        COMMAND "${O2N_BISON}" -o "${_gen}/glsl/glcpp/glcpp-parse.c" -p glcpp_parser_
                "--defines=${_gen}/glsl/glcpp/glcpp-parse.h" "${_glsl}/glcpp/glcpp-parse.y"
        DEPENDS "${_glsl}/glcpp/glcpp-parse.y")
    add_custom_command(OUTPUT "${_gen}/glsl/glcpp/glcpp-lex.c"
        COMMAND "${O2N_FLEX}" -o "${_gen}/glsl/glcpp/glcpp-lex.c" "${_glsl}/glcpp/glcpp-lex.l"
        DEPENDS "${_glsl}/glcpp/glcpp-lex.l")
    set(_uam_gen_files "${_gen}/glsl/glsl_parser.cpp" "${_gen}/glsl/glsl_lexer.cpp"
        "${_gen}/glsl/glcpp/glcpp-parse.c" "${_gen}/glsl/glcpp/glcpp-lex.c")
    foreach(v enum constant strings)
        if(v STREQUAL "enum")
            set(_out "${_gen}/glsl/ir_expression_operation.h")
        else()
            set(_out "${_gen}/glsl/ir_expression_operation_${v}.h")
        endif()
        add_custom_command(OUTPUT "${_out}"
            COMMAND "${Python3_EXECUTABLE}" "${_glsl}/ir_expression_operation.py" ${v} > "${_out}"
            DEPENDS "${_glsl}/ir_expression_operation.py")
        list(APPEND _uam_gen_files "${_out}")
    endforeach()

    # uam's meson.build files, less source/main.cpp (its command line).
    set(_uam_sources
    source/compiler_iface.cpp
    source/glsl_frontend.cpp
    source/mini-os.c
    source/tgsi_support.cpp
    mesa-imported/codegen/nv50_ir.cpp
    mesa-imported/codegen/nv50_ir_bb.cpp
    mesa-imported/codegen/nv50_ir_build_util.cpp
    mesa-imported/codegen/nv50_ir_emit_gk110.cpp
    mesa-imported/codegen/nv50_ir_emit_gm107.cpp
    mesa-imported/codegen/nv50_ir_emit_nv50.cpp
    mesa-imported/codegen/nv50_ir_emit_nvc0.cpp
    mesa-imported/codegen/nv50_ir_from_tgsi.cpp
    mesa-imported/codegen/nv50_ir_graph.cpp
    mesa-imported/codegen/nv50_ir_lowering_gm107.cpp
    mesa-imported/codegen/nv50_ir_lowering_nv50.cpp
    mesa-imported/codegen/nv50_ir_lowering_nvc0.cpp
    mesa-imported/codegen/nv50_ir_peephole.cpp
    mesa-imported/codegen/nv50_ir_print.cpp
    mesa-imported/codegen/nv50_ir_ra.cpp
    mesa-imported/codegen/nv50_ir_ssa.cpp
    mesa-imported/codegen/nv50_ir_target.cpp
    mesa-imported/codegen/nv50_ir_target_gm107.cpp
    mesa-imported/codegen/nv50_ir_target_nv50.cpp
    mesa-imported/codegen/nv50_ir_target_nvc0.cpp
    mesa-imported/codegen/nv50_ir_util.cpp
    mesa-imported/tgsi/tgsi_aa_point.c
    mesa-imported/tgsi/tgsi_build.c
    mesa-imported/tgsi/tgsi_dump.c
    mesa-imported/tgsi/tgsi_emulate.c
    mesa-imported/tgsi/tgsi_from_mesa.c
    mesa-imported/tgsi/tgsi_info.c
    mesa-imported/tgsi/tgsi_iterate.c
    mesa-imported/tgsi/tgsi_lowering.c
    mesa-imported/tgsi/tgsi_parse.c
    mesa-imported/tgsi/tgsi_point_sprite.c
    mesa-imported/tgsi/tgsi_sanity.c
    mesa-imported/tgsi/tgsi_scan.c
    mesa-imported/tgsi/tgsi_strings.c
    mesa-imported/tgsi/tgsi_text.c
    mesa-imported/tgsi/tgsi_transform.c
    mesa-imported/tgsi/tgsi_two_side.c
    mesa-imported/tgsi/tgsi_ureg.c
    mesa-imported/tgsi/tgsi_util.c
    mesa-imported/util/bitscan.c
    mesa-imported/util/half_float.c
    mesa-imported/util/hash_table.c
    mesa-imported/util/ralloc.c
    mesa-imported/util/set.c
    mesa-imported/util/string_buffer.c
    mesa-imported/util/strtod.c
    mesa-imported/util/u_bitmask.c
    mesa-imported/util/u_debug.c
    mesa-imported/util/u_format.c
    mesa-imported/cso_cache/cso_cache.c
    mesa-imported/cso_cache/cso_hash.c
    mesa-imported/glsl/ast_array_index.cpp
    mesa-imported/glsl/ast_expr.cpp
    mesa-imported/glsl/ast_function.cpp
    mesa-imported/glsl/ast_to_hir.cpp
    mesa-imported/glsl/ast_type.cpp
    mesa-imported/glsl/builtin_functions.cpp
    mesa-imported/glsl/builtin_types.cpp
    mesa-imported/glsl/builtin_variables.cpp
    mesa-imported/glsl/generate_ir.cpp
    mesa-imported/glsl/glsl_parser_extras.cpp
    mesa-imported/glsl/glsl_symbol_table.cpp
    mesa-imported/glsl/hir_field_selection.cpp
    mesa-imported/glsl/ir.cpp
    mesa-imported/glsl/ir_array_refcount.cpp
    mesa-imported/glsl/ir_basic_block.cpp
    mesa-imported/glsl/ir_builder.cpp
    mesa-imported/glsl/ir_clone.cpp
    mesa-imported/glsl/ir_constant_expression.cpp
    mesa-imported/glsl/ir_equals.cpp
    mesa-imported/glsl/ir_expression_flattening.cpp
    mesa-imported/glsl/ir_function.cpp
    mesa-imported/glsl/ir_function_can_inline.cpp
    mesa-imported/glsl/ir_function_detect_recursion.cpp
    mesa-imported/glsl/ir_hierarchical_visitor.cpp
    mesa-imported/glsl/ir_hv_accept.cpp
    mesa-imported/glsl/ir_print_visitor.cpp
    mesa-imported/glsl/ir_reader.cpp
    mesa-imported/glsl/ir_rvalue_visitor.cpp
    mesa-imported/glsl/ir_set_program_inouts.cpp
    mesa-imported/glsl/ir_validate.cpp
    mesa-imported/glsl/ir_variable_refcount.cpp
    mesa-imported/glsl/link_atomics.cpp
    mesa-imported/glsl/link_functions.cpp
    mesa-imported/glsl/link_interface_blocks.cpp
    mesa-imported/glsl/link_uniform_block_active_visitor.cpp
    mesa-imported/glsl/link_uniform_blocks.cpp
    mesa-imported/glsl/link_uniform_initializers.cpp
    mesa-imported/glsl/link_uniforms.cpp
    mesa-imported/glsl/link_varyings.cpp
    mesa-imported/glsl/linker.cpp
    mesa-imported/glsl/linker_util.cpp
    mesa-imported/glsl/loop_analysis.cpp
    mesa-imported/glsl/loop_unroll.cpp
    mesa-imported/glsl/lower_blend_equation_advanced.cpp
    mesa-imported/glsl/lower_buffer_access.cpp
    mesa-imported/glsl/lower_const_arrays_to_uniforms.cpp
    mesa-imported/glsl/lower_cs_derived.cpp
    mesa-imported/glsl/lower_discard.cpp
    mesa-imported/glsl/lower_discard_flow.cpp
    mesa-imported/glsl/lower_distance.cpp
    mesa-imported/glsl/lower_if_to_cond_assign.cpp
    mesa-imported/glsl/lower_instructions.cpp
    mesa-imported/glsl/lower_int64.cpp
    mesa-imported/glsl/lower_jumps.cpp
    mesa-imported/glsl/lower_mat_op_to_vec.cpp
    mesa-imported/glsl/lower_named_interface_blocks.cpp
    mesa-imported/glsl/lower_noise.cpp
    mesa-imported/glsl/lower_offset_array.cpp
    mesa-imported/glsl/lower_output_reads.cpp
    mesa-imported/glsl/lower_packed_varyings.cpp
    mesa-imported/glsl/lower_packing_builtins.cpp
    mesa-imported/glsl/lower_shared_reference.cpp
    mesa-imported/glsl/lower_subroutine.cpp
    mesa-imported/glsl/lower_tess_level.cpp
    mesa-imported/glsl/lower_texture_projection.cpp
    mesa-imported/glsl/lower_ubo_reference.cpp
    mesa-imported/glsl/lower_variable_index_to_cond_assign.cpp
    mesa-imported/glsl/lower_vec_index_to_cond_assign.cpp
    mesa-imported/glsl/lower_vec_index_to_swizzle.cpp
    mesa-imported/glsl/lower_vector.cpp
    mesa-imported/glsl/lower_vector_derefs.cpp
    mesa-imported/glsl/lower_vector_insert.cpp
    mesa-imported/glsl/lower_vertex_id.cpp
    mesa-imported/glsl/opt_algebraic.cpp
    mesa-imported/glsl/opt_array_splitting.cpp
    mesa-imported/glsl/opt_conditional_discard.cpp
    mesa-imported/glsl/opt_constant_folding.cpp
    mesa-imported/glsl/opt_constant_propagation.cpp
    mesa-imported/glsl/opt_constant_variable.cpp
    mesa-imported/glsl/opt_copy_propagation_elements.cpp
    mesa-imported/glsl/opt_dead_builtin_variables.cpp
    mesa-imported/glsl/opt_dead_builtin_varyings.cpp
    mesa-imported/glsl/opt_dead_code.cpp
    mesa-imported/glsl/opt_dead_code_local.cpp
    mesa-imported/glsl/opt_dead_functions.cpp
    mesa-imported/glsl/opt_flatten_nested_if_blocks.cpp
    mesa-imported/glsl/opt_flip_matrices.cpp
    mesa-imported/glsl/opt_function_inlining.cpp
    mesa-imported/glsl/opt_if_simplification.cpp
    mesa-imported/glsl/opt_minmax.cpp
    mesa-imported/glsl/opt_rebalance_tree.cpp
    mesa-imported/glsl/opt_redundant_jumps.cpp
    mesa-imported/glsl/opt_structure_splitting.cpp
    mesa-imported/glsl/opt_swizzle.cpp
    mesa-imported/glsl/opt_tree_grafting.cpp
    mesa-imported/glsl/opt_vectorize.cpp
    mesa-imported/glsl/propagate_invariance.cpp
    mesa-imported/glsl/s_expression.cpp
    mesa-imported/glsl/serialize.cpp
    mesa-imported/glsl/standalone_scaffolding.cpp
    mesa-imported/glsl/string_to_uint_map.cpp
    mesa-imported/glsl/glcpp/pp.c
    mesa-imported/compiler/blob.c
    mesa-imported/compiler/glsl_types.cpp
    mesa-imported/compiler/shader_enums.c
    mesa-imported/program/ir_to_mesa.cpp
    mesa-imported/program/prog_instruction.c
    mesa-imported/program/prog_parameter.c
    mesa-imported/program/symbol_table.c
    mesa-imported/state_tracker/st_format.c
    mesa-imported/state_tracker/st_glsl_to_tgsi.cpp
    mesa-imported/state_tracker/st_glsl_to_tgsi_array_merge.cpp
    mesa-imported/state_tracker/st_glsl_to_tgsi_private.cpp
    mesa-imported/state_tracker/st_glsl_to_tgsi_temprename.cpp
    mesa-imported/state_tracker/st_glsl_types.cpp
    mesa-imported/main/imports.c
    mesa-imported/main/shaderimage.c
    mesa-imported/main/uniform_query.cpp
    mesa-imported/main/uniforms.c
    )
    list(TRANSFORM _uam_sources PREPEND "${O2N_UAM_SRC}/")
    add_library(o2n_uam STATIC ${_uam_sources} ${_uam_gen_files}
        "${CMAKE_CURRENT_SOURCE_DIR}/lsfg/uam_bridge.cpp")
    target_include_directories(o2n_uam PUBLIC "${O2N_UAM_SRC}/source" "${O2N_UAM_SRC}/mesa-imported"
        PRIVATE "${O2N_UAM_SRC}" "${_gen}" "${_gen}/glsl" "${_gen}/glsl/glcpp")
    target_compile_definitions(o2n_uam PRIVATE "PACKAGE_STRING=\"uam 1.1.0\"" DESKTOP
        _USE_MATH_DEFINES _GNU_SOURCE HAVE_POSIX_MEMALIGN NDEBUG)
    set_target_properties(o2n_uam PROPERTIES C_STANDARD 99 C_EXTENSIONS ON CXX_STANDARD 11
        CXX_EXTENSIONS ON)
    target_compile_options(o2n_uam PRIVATE -O2 -w -fno-strict-aliasing -ffunction-sections
        -fdata-sections $<$<COMPILE_LANGUAGE:CXX>:-Wno-class-memaccess>)

    set(_sc "${O2N_SPIRV_CROSS_SRC}")
    add_library(o2n_spirv_cross STATIC "${_sc}/spirv_cfg.cpp" "${_sc}/spirv_cross.cpp"
        "${_sc}/spirv_cross_parsed_ir.cpp" "${_sc}/spirv_glsl.cpp" "${_sc}/spirv_parser.cpp")
    target_include_directories(o2n_spirv_cross SYSTEM PUBLIC "${_sc}")
    target_compile_options(o2n_spirv_cross PRIVATE -O2 -w -fexceptions -ffunction-sections
        -fdata-sections)

    set(_lsfg "${O2N_ROOT}/third_party/lsfg-deko3d")
    add_library(o2n_lsfg_prepare STATIC
        "${_lsfg}/src/cache_format.cpp" "${_lsfg}/src/cache_load.cpp" "${_lsfg}/src/cache_store.cpp"
        "${_lsfg}/src/dksh.cpp" "${_lsfg}/src/error.cpp" "${_lsfg}/src/image_graph.cpp"
        "${_lsfg}/src/pe_resources.cpp" "${_lsfg}/src/prepare.cpp" "${_lsfg}/src/sha256.cpp"
        "${_lsfg}/src/shader_set.cpp" "${_lsfg}/src/spirv_module.cpp" "${_lsfg}/src/translate.cpp"
        "${CMAKE_CURRENT_SOURCE_DIR}/lsfg/uam_compile.cpp")
    target_include_directories(o2n_lsfg_prepare PUBLIC "${_lsfg}/include" "${CMAKE_CURRENT_SOURCE_DIR}/lsfg")
    set_target_properties(o2n_lsfg_prepare PROPERTIES CXX_STANDARD 20 CXX_EXTENSIONS OFF)
    target_compile_options(o2n_lsfg_prepare PRIVATE -O2 -w -fexceptions -ffunction-sections
        -fdata-sections)
    target_link_libraries(o2n_lsfg_prepare PRIVATE o2n_spirv_cross o2n_uam)
endif()
