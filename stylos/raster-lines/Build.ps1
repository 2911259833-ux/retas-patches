param([Parameter(Mandatory)][string]$OutputDirectory,[string]$BuildDirectory,[string]$CMake='cmake')
$ErrorActionPreference='Stop'
# The build host needs x64 UCRT MinGW-w64, Ninja and CMake. The deployed
# worker and its numerical libraries are local to this plugin.
$compiler = Get-Command g++.exe -ErrorAction Stop
$toolbin = Split-Path $compiler.Source
$work = Join-Path $BuildDirectory 'raster-lines'
$dest = Join-Path $OutputDirectory 'native'
New-Item -ItemType Directory -Force $work,$dest | Out-Null
$deps = Get-Content (Join-Path $PSScriptRoot 'native/dependencies.json') -Raw | ConvertFrom-Json
foreach($dep in $deps){
    $archive=Join-Path $work ($dep.name+'.pkg')
    $dir=Join-Path $work $dep.name
    if(!(Test-Path $archive) -or (Get-FileHash $archive).Hash -ne $dep.sha256){
        & curl.exe -fLsS --retry 2 --max-time 600 $dep.url -o $archive
        if($LASTEXITCODE -or (Get-FileHash $archive).Hash -ne $dep.sha256){throw "Download verification failed for $($dep.name)"}
    }
    if(!(Test-Path "$dir/.ready")){
        New-Item -ItemType Directory -Force $dir|Out-Null
        & tar.exe -xf $archive -C $dir
        if($LASTEXITCODE){throw "Extraction failed for $($dep.name)"}
        [IO.File]::WriteAllText("$dir/.ready",$dep.sha256)
    }
}
$cvSource=(Get-ChildItem (Join-Path $work 'opencv-src') -Directory | Select-Object -First 1).FullName + '/opencv'
$cvInstall=Join-Path $work cv
& $CMake -S $cvSource -B "$work/opencv-build" -G Ninja "-DCMAKE_INSTALL_PREFIX=$cvInstall" -DCMAKE_BUILD_TYPE=Release '-DBUILD_LIST=core,imgproc' -DBUILD_SHARED_LIBS=OFF -DBUILD_TESTS=OFF -DBUILD_PERF_TESTS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_opencv_apps=OFF -DBUILD_JAVA=OFF -DWITH_IPP=OFF -DWITH_ITT=OFF -DWITH_LAPACK=OFF -DWITH_TBB=OFF -DWITH_OPENCL=OFF -DWITH_OPENMP=OFF -DCPU_DISPATCH= -DWITH_EIGEN=OFF -DBUILD_ZLIB=ON
if($LASTEXITCODE){throw 'Configuring the OpenCV image kernels failed'}
& $CMake --build "$work/opencv-build" --target install --parallel 4
if($LASTEXITCODE){throw 'Building the OpenCV image kernels failed'}
$prefixes=@($deps | Where-Object {$_.name -eq 'eigen'} | ForEach-Object {Join-Path $work "$($_.name)/ucrt64"})
$ncnn=Join-Path $work 'ncnn/ncnn-20261020-windows-vs2017-shared/x64'
$prefixes+=$ncnn
$build=Join-Path $work 'build'
& $CMake -S (Join-Path $PSScriptRoot native) -B $build -G Ninja "-DCMAKE_PREFIX_PATH=$($prefixes -join ';')" "-Dncnn_path=$ncnn/lib/ncnn.lib" "-DOPENCV_KERNEL_DIR=$cvInstall" -DCMAKE_BUILD_TYPE=Release
if($LASTEXITCODE){throw 'Configuring the raster workers failed'}
& $CMake --build $build --parallel 3
if($LASTEXITCODE){throw 'Compiling the raster workers failed'}
$fast=Join-Path $build StylosFastLines64.exe
$gaussian=Join-Path $build StylosGaussianLines64.exe
$fine=Join-Path $build StylosFineLines64.exe
Copy-Item $fast,$gaussian,$fine $dest
Copy-Item (Join-Path $PSScriptRoot 'native/topology.bin') $dest
foreach($model in @('brush','narrow')){
    foreach($ext in @('param','bin')){ Copy-Item (Join-Path $PSScriptRoot "native/$model.$ext") $dest }
}
$directories=@($prefixes|ForEach-Object {Join-Path $_ bin})+@($toolbin)
$seen=@{}; $pending = New-Object 'System.Collections.Generic.Queue[string]'
$pending.Enqueue($fast)
$pending.Enqueue($gaussian)
$pending.Enqueue($fine)
while($pending.Count){
    $binary=$pending.Dequeue()
    $imports = & (Join-Path $toolbin objdump.exe) -p $binary | Select-String 'DLL Name:\s+(.+)$'
    if($LASTEXITCODE){throw "Could not inspect $binary"}
    foreach($line in $imports){
        $name=$line.Matches[0].Groups[1].Value.Trim()
        if($seen[$name]){continue};$seen[$name]=$true
        if($name -notmatch '^(lib|zlib1\.dll$|ncnn\.dll$)'){continue}
        $dll=$directories|ForEach-Object {Join-Path $_ $name}|Where-Object {Test-Path -LiteralPath $_}|Select-Object -First 1
        if(!$dll){throw "Missing native dependency $name"}
        Copy-Item -LiteralPath $dll -Destination $dest
        $pending.Enqueue($dll)
    }
}
$notices=Join-Path $dest licenses
New-Item -ItemType Directory -Force $notices | Out-Null
foreach($dir in $prefixes){
    $licenses=Join-Path $dir 'share/licenses'
    if(Test-Path $licenses){Copy-Item "$licenses/*" $notices -Recurse -Force}
}
Copy-Item (Join-Path $PSScriptRoot native/THIRD-PARTY.txt) $notices
Copy-Item (Join-Path $cvSource LICENSE) (Join-Path $notices OpenCV-LICENSE.txt)
Copy-Item (Join-Path $cvSource '3rdparty/zlib/LICENSE') (Join-Path $notices zlib-LICENSE.txt)
