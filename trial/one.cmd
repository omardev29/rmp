@echo off
call "%VS%\VC\Auxiliary\Build\vcvarsall.bat" x64 -vcvars_ver=%1 > nul 2>&1
if errorlevel 1 ( echo RESULT %2-%1 not-here & exit /b 0 )
echo toolset %VCToolsVersion%
rmdir /s /q b 2> nul
cmake -S . -B b -G Ninja -DPLATFORM=Memory -DBUILD_TESTS=ON -DRMP_DEV_TOOLCHAIN=OFF -DRMP_SANITIZE=OFF -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=%2 -DCMAKE_CXX_COMPILER=%2 > conf.log 2>&1 || ( powershell -c "gc conf.log -tail 25" & echo RESULT %2-%1 configure-failed )
findstr /c:"CXX compiler identification" conf.log
ninja -C b -k 0 rmp ray_test unit_test > build.log 2>&1 && ( echo RESULT %2-%1 cpp20 BUILDS & b\unit_test "-tse=audio: device" > run.log 2>&1 & call echo tests exit %%errorlevel%% & findstr /c:"[doctest] test cases" run.log ) || ( echo RESULT %2-%1 cpp20 FAILS & powershell -c "sls -path build.log -pattern 'error' | select -first 25 | %% Line" )
for %%s in (c++20 c++23preview c++latest) do %2 /nologo /Zs /std:%%s /EHsc /utf-8 /Iinclude /Ithirdparty /Ithirdparty\raylib\src /DRMP_PRODUCTION_BUILD=0 "/DRMP_RESOURCES_PATH=\"./r/\"" trial\heads.cpp > h.log 2>&1 && echo RESULT %2-%1 headers %%s ok || ( echo RESULT %2-%1 headers %%s NO & powershell -c "gc h.log -tail 4" )
for %%w in (EXPECTED MONADIC THIS PRINT MDSPAN) do %2 /nologo /Zs /std:c++latest /EHsc /DTRY_%%w trial\new.cpp > h.log 2>&1 && echo RESULT %2-%1 latest %%w ok || echo RESULT %2-%1 latest %%w no
exit /b 0
