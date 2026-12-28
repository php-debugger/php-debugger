<?php
// Generates package.xml, so the extension can be installed with `pecl install package.xml`
// (used by mlocati/docker-php-extension-installer). Usage: php contrib/package-xml.php > package.xml
// On any problem it writes to STDERR and exits with 1, so a broken file never looks like a success.

function fail(string $message): never
{
    fwrite(STDERR, "package-xml.php: $message\n");
    exit(1);
}

ini_set('display_errors', 'stderr');
set_error_handler(fn (int $no, string $message) => fail($message));

chdir(dirname(__DIR__));

if (!preg_match('/^#define XDEBUG_VERSION\s+"([^"]+)"/m', file_get_contents('php_xdebug.h'), $m)) {
    fail('XDEBUG_VERSION not found in php_xdebug.h');
}
$version = $m[1];
$stability = version_compare($version, '1.0.0', '<') ? 'beta' : 'stable';

exec('git ls-files', $gitFiles, $exitCode);
if ($exitCode !== 0 || !$gitFiles) {
    fail('"git ls-files" returned no files, run this script inside a git checkout');
}

$files = '';
foreach ($gitFiles as $file) {
    if (preg_match('#^(src/.*\.[ch]|m4/.*\.m4|[^/]+\.[ch]|config\.(m4|w32)|Makefile\.frag|template\.rc|php_xdebug\.stub\.php)$#', $file)) {
        $role = 'src';
    } elseif (in_array($file, ['README.md', 'CREDITS', 'LICENSE'], true)) {
        $role = 'doc';
    } elseif (str_starts_with($file, 'src/')) {
        fail("$file is not a .c/.h file, add its type to package-xml.php");
    } else {
        continue;
    }
    $files .= "   <file name=\"$file\" role=\"$role\" />\n";
}
if (!str_contains($files, '"config.m4"')) {
    fail('config.m4 is missing from the file list');
}

$date = date('Y-m-d');

echo <<<XML
<?xml version="1.0" encoding="UTF-8"?>
<package version="2.0" xmlns="http://pear.php.net/dtd/package-2.0">
 <name>php_debugger</name>
 <channel>pecl.php.net</channel>
 <summary>Zero-overhead step debugger for PHP</summary>
 <description>A step debugger for PHP forked from Xdebug, with profiling, tracing and code coverage removed.</description>
 <lead>
  <name>Roman Pronskiy</name>
  <user>pronskiy</user>
  <email>info@php-debugger.dev</email>
  <active>yes</active>
 </lead>
 <date>$date</date>
 <version>
  <release>$version</release>
  <api>$version</api>
 </version>
 <stability>
  <release>$stability</release>
  <api>$stability</api>
 </stability>
 <license uri="https://xdebug.org/license/1.03" filesource="LICENSE">Xdebug-1.03</license>
 <notes>See https://github.com/php-debugger/php-debugger/releases</notes>
 <contents>
  <dir name="/">
$files  </dir>
 </contents>
 <dependencies>
  <required>
   <php>
    <min>8.2.0</min>
   </php>
   <pearinstaller>
    <min>1.9.1</min>
   </pearinstaller>
  </required>
 </dependencies>
 <providesextension>php_debugger</providesextension>
 <zendextsrcrelease />
</package>

XML;
