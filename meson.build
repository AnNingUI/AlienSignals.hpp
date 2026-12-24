# ============================================================================
# meson.build — Meson build for alien_signals (C++20 signal-based reactive core)
# ============================================================================
# Usage:
#   meson setup build
#   meson compile -C build
#   meson test -C build
#
# Targets:
#   alien_signals_dep    header-only dependency (always available)
#   alien_signals_mod    C++20 module library (experimental, Meson >= 1.3,
#                        module-capable compiler: clang >= 16 / MSVC 17.5+ /
#                        GCC >= 14); the module interface is GENERATED from
#                        alien_signals.hxx with Meson's own python, so no
#                        external scripts are required
#   alien_signals_demo / alien_signals_test / alien_signals_bench
#
# Options (meson_options.txt):
#   -Dbuild_module=true|false   (auto-disabled on Meson < 1.3)
#   -Dbuild_bench=true|false
#
# clangd users: the build dir contains compile_commands.json automatically.
# ============================================================================
project('alien_signals', 'cpp',
  version: '0.1.0',
  meson_version: '>=0.63',
  default_options: ['cpp_std=c++20', 'warning_level=2'])

# Source files are UTF-8 (comments contain non-ASCII); keep MSVC from
# misinterpreting them under the system codepage (avoids C4819).
add_project_arguments(
  meson.get_compiler('cpp').get_supported_arguments('/utf-8'),
  language: 'cpp')

# --- options ---------------------------------------------------------------
build_module = get_option('build_module')
build_bench = get_option('build_bench')

if build_module and meson.version().version_compare('<1.3')
  warning('C++20 modules need Meson >= 1.3; disabling build_module (header-only usage remains available).')
  build_module = false
endif

# --- header-only dependency (always works) ---------------------------------
alien_signals_dep = declare_dependency(
  include_directories: include_directories('.'),
)

# --- C++20 module library --------------------------------------------------
# Meson 1.x's built-in C++ module pipeline is unusable for this project:
#  - its regex depscan cannot parse module names containing '_' (silently
#    provides no build ordering), and
#  - it never injects the module reference flag into consumers
#    (/reference for MSVC, -fmodule-file for clang).
# So we compile the module interface manually per compiler.
if build_module
  py = import('python').find_installation()
  cpp = meson.get_compiler('cpp')
  cpp_id = cpp.get_id()

  if cpp_id == 'msvc'
    # ---- MSVC: .ixx is the module-interface extension (cl does not know
    # .cppm); cl auto-recognizes .ixx, we only need to wire the consumer.
    gen_mod = custom_target('alien_signals_cppm',
      input: 'alien_signals.hxx',
      output: 'alien_signals.ixx',
      command: [py, files('scripts/generate_module.py'), '@INPUT@', '@OUTPUT@'],
    )
    # Same CRT the rest of the build uses (avoids C5050 / LNK4098).
    vscrt = get_option('b_vscrt')
    if vscrt == 'from_buildtype'
      vscrt = get_option('buildtype') == 'debug' ? 'mdd' : 'md'
    endif
    crt_flag = {'none': [], 'md': ['/MD'], 'mdd': ['/MDd'],
                'mt': ['/MT'], 'mtd': ['/MTd']}[vscrt]
    mod = custom_target('alien_signals_mod',
      input: gen_mod,
      output: ['alien_signals_mod.obj', 'alien_signals.ifc'],
      # /utf-8 + /EHsc mirror Meson's defaults so the IFC environment matches
      # the consumers (avoids C5050 warnings).
      command: [cpp.cmd_array(), '/nologo', '/interface', '/std:c++latest',
                '/utf-8', '/EHsc', crt_flag, '/c', '@INPUT@', '/Fo:@OUTPUT0@'],
    )
    alien_signals_demo = executable('alien_signals_demo',
      ['test/module_demo.cpp', mod],
      override_options: ['cpp_std=c++latest'],
      cpp_args: ['/reference', 'alien_signals=alien_signals.ifc'])

  elif cpp_id == 'clang'
    # ---- clang (GNU driver): .cppm + --precompile -> .pcm, consumers get
    # -fmodule-file. (Meson's own clang path relies on -fmodules-ts, removed
    # in clang >= 17.)
    gen_mod = custom_target('alien_signals_cppm',
      input: 'alien_signals.hxx',
      output: 'alien_signals.cppm',
      command: [py, files('scripts/generate_module.py'), '@INPUT@', '@OUTPUT@'],
    )
    pcm = custom_target('alien_signals_pcm',
      input: gen_mod,
      output: 'alien_signals.pcm',
      command: [cpp.cmd_array(), '-std=c++20', '--precompile', '@INPUT@',
                '-o', '@OUTPUT@'],
    )
    mod = custom_target('alien_signals_mod',
      input: pcm,
      output: 'alien_signals_mod.o',
      command: [cpp.cmd_array(), '-std=c++20', '-c', '@INPUT@', '-o', '@OUTPUT@'],
    )
    alien_signals_demo = executable('alien_signals_demo',
      ['test/module_demo.cpp', mod, pcm],
      cpp_args: ['-fmodule-file=alien_signals=alien_signals.pcm'])

  elif cpp_id == 'gcc'
    # GCC's Modules TS: gcc < 16 is unusable (gcc 15 segfaults when module
    # consumers instantiate our templates; gcc 16 fixed that ICE). Also, gcc
    # leaks a module interface's GMF standard-header declarations into
    # consumers, so a consumer that #includes the same headers gets
    # redefinitions — GCC consumers must IMPORT everything (header units),
    # which we wire up below.
    if cpp.version().version_compare('<16')
      warning('GCC C++20 modules (-fmodules-ts) need gcc >= 16 (gcc 15 has ' +
              'an ICE when module consumers instantiate exported templates); ' +
              'disabling build_module (header-only usage remains available).')
      build_module = false
    else
      # Locate the libstdc++ include dir (where the standard headers live).
      r = run_command(cpp.cmd_array() + ['-E', '-x', 'c++', '-v', files('alien_signals.hxx')],
                      check: false)
      std_inc = ''
      started = false
      foreach line : r.stderr().split('\n')
        if started and std_inc == ''
          t = line.strip()
          if t != ''
            std_inc = t
          endif
        endif
        if line.strip() == '#include <...> search starts here:'
          started = true
        endif
      endforeach
      if std_inc == ''
        error('Could not locate the libstdc++ include directory for header units')
      endif

      # Pre-build the standard headers as header units (gcc caches them in
      # gcm.cache/; consumers find them automatically).
      gcc_hdrs = ['concepts', 'cstddef', 'cstdint', 'cstdlib', 'cstring',
                  'new', 'optional', 'string_view', 'type_traits', 'utility',
                  'cstdio', 'memory']
      hu_targets = []
      foreach h : gcc_hdrs
        hu_targets += custom_target('hu_' + h,
          input: std_inc + '/' + h,
          output: 'hu_' + h + '.o',
          command: [cpp.cmd_array(), '-std=c++20', '-fmodules-ts',
                    '-fmodule-header', '-x', 'c++', '-c', '@INPUT@', '-o', '@OUTPUT@'],
        )
      endforeach

      # Import-style module interface: `import <header>;` in the module
      # purview instead of #include in the global module fragment.
      gen_mod = custom_target('alien_signals_cppm',
        input: 'alien_signals.hxx',
        output: 'alien_signals.cppm',
        command: [py, files('scripts/generate_module.py'), '--imports',
                  '@INPUT@', '@OUTPUT@'],
      )
      mod = custom_target('alien_signals_mod',
        input: gen_mod,
        output: 'alien_signals_mod.o',
        depends: hu_targets,
        command: [cpp.cmd_array(), '-std=c++20', '-fmodules-ts', '-c', '@INPUT@',
                  '-o', '@OUTPUT@'],
      )
      # Both demo consumers are compiled: module_demo.cpp (plain #include
      # <cstdio>) and module_demo_gcc.cpp (import <cstdio>;). Both are built
      # via custom_target so the interface .gcm and the header-unit .gcm
      # files (found via gcm.cache) provably exist first — gcc resolves
      # imports with no explicit flag, so build ordering is the only
      # requirement.
      demo_obj = custom_target('alien_signals_demo_obj',
        input: ['test/module_demo.cpp', mod] + hu_targets,
        output: 'alien_signals_demo_obj.o',
        command: [cpp.cmd_array(), '-std=c++20', '-fmodules-ts', '-c', '@INPUT0@',
                  '-o', '@OUTPUT@'],
      )
      alien_signals_demo = executable('alien_signals_demo', [demo_obj, mod])

      demo_gcc_obj = custom_target('alien_signals_demo_gcc_obj',
        input: ['test/module_demo_gcc.cpp', mod] + hu_targets,
        output: 'alien_signals_demo_gcc_obj.o',
        command: [cpp.cmd_array(), '-std=c++20', '-fmodules-ts', '-c', '@INPUT0@',
                  '-o', '@OUTPUT@'],
      )
      alien_signals_demo_gcc = executable('alien_signals_demo_gcc', [demo_gcc_obj, mod])
    endif

  else
    # GCC (and clang-cl) module wiring in Meson is not supported upstream;
    # use CMake for C++20 modules with those compilers.
    warning('C++20 modules via Meson are not supported for the ' + cpp_id +
            ' compiler; disabling build_module (header-only usage remains ' +
            'available). Use CMake for C++20 modules.')
    build_module = false
  endif
endif

# --- tests ------------------------------------------------------------------
alien_signals_test = executable('alien_signals_test', 'test/test_comprehensive.cpp',
  dependencies: [alien_signals_dep])
test('alien_signals.correctness', alien_signals_test)

# regression tests for the issues in ISSUES.zh.md
alien_signals_test_fixes = executable('alien_signals_test_fixes', 'test/test_fixes.cpp',
  dependencies: [alien_signals_dep])
test('alien_signals.fixes', alien_signals_test_fixes)

if build_module
  test('alien_signals.demo', alien_signals_demo)
  if meson.get_compiler('cpp').get_id() == 'gcc'
    test('alien_signals.demo_gcc', alien_signals_demo_gcc)
  endif
endif

# --- benchmark --------------------------------------------------------------
if build_bench
  alien_signals_bench = executable('alien_signals_bench', 'bench/bench.cpp',
    dependencies: [alien_signals_dep])
endif
