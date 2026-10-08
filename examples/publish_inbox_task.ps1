param(
    [Parameter(Mandatory = $true)][ValidateNotNullOrEmpty()][string]$InboxPath,
    [Parameter(Mandatory = $true)][ValidateLength(1, 512)][string]$SourceId,
    [Parameter(Mandatory = $true)][ValidateLength(1, 512)][string]$Title,
    [ValidateLength(0, 65536)][string]$Description = "",
    [ValidateLength(0, 128)][string]$Category = "",
    [ValidateRange(1, 5)][int]$Priority = 3,
    [ValidateLength(0, 64)][string]$DueDate = "",
    [string[]]$Tags = @()
)

$ErrorActionPreference = "Stop"
if ([string]::IsNullOrWhiteSpace($SourceId) -or [string]::IsNullOrWhiteSpace($Title)) {
    throw "SourceId and Title must not be blank."
}
if ($Tags.Count -gt 32) { throw "At most 32 tags are supported." }
foreach ($tag in $Tags) {
    if ($null -eq $tag -or $tag.Length -gt 128) { throw "Invalid tag." }
}
if ($DueDate -ne "") {
    $parsedDate = [DateTimeOffset]::MinValue
    if ($DueDate -notmatch '^\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}(\.\d+)?(Z|[+-]\d{2}:\d{2})?$' -or
        -not [DateTimeOffset]::TryParse($DueDate, [ref]$parsedDate)) {
        throw "DueDate must be a valid ISO 8601 date-time."
    }
}
$encoding = [Text.UTF8Encoding]::new($false)
$payload = [ordered]@{
    version = 1
    sourceId = $SourceId
    title = $Title
    description = $Description
    category = $Category
    priority = $Priority
    dueDate = $DueDate
    tags = @($Tags)
} | ConvertTo-Json -Depth 4 -Compress
$bytes = $encoding.GetBytes($payload)
if ($bytes.Length -gt 256 * 1024) { throw "Task exceeds the 256 KiB file limit." }
$hasher = [Security.Cryptography.SHA256]::Create()
try {
    $name = [BitConverter]::ToString($hasher.ComputeHash($encoding.GetBytes($SourceId))).Replace("-", "").ToLowerInvariant()
} finally {
    $hasher.Dispose()
}
$directory = [IO.Path]::GetFullPath($InboxPath)
[IO.Directory]::CreateDirectory($directory) | Out-Null
$destination = [IO.Path]::Combine($directory, "$name.json")
if ([IO.File]::Exists($destination)) {
    if ([IO.File]::ReadAllText($destination, $encoding) -ne $payload) {
        throw "SourceId already published with different content. Reuse the original task mapping."
    }
    Write-Output "Already published: $destination"
    return
}
$temporary = [IO.Path]::Combine($directory, "$name.$([Guid]::NewGuid().ToString('N')).tmp")
try {
    $stream = [IO.FileStream]::new($temporary, [IO.FileMode]::CreateNew, [IO.FileAccess]::Write, [IO.FileShare]::None)
    try {
        $stream.Write($bytes, 0, $bytes.Length)
        $stream.Flush($true)
    } finally {
        $stream.Dispose()
    }
    [IO.File]::Move($temporary, $destination)
    Write-Output "Published: $destination"
} finally {
    if ([IO.File]::Exists($temporary)) { [IO.File]::Delete($temporary) }
}