--TEST--
Coroutines that open one phar at once share it
--EXTENSIONS--
phar
--INI--
phar.readonly=0
--FILE--
<?php

/* Each of them read the archive and all but one lost what they had read: a debug build reports the leak. */

use function Async\await;
use function Async\spawn;

$name = sys_get_temp_dir() . '/async_phar_open_' . getmypid();

/* In another process: an archive that this one has made is open already. */
$make = <<<'PHP'
    foreach (['.phar', '.phar.tar', '.phar.zip'] as $extension) {
        $phar = new Phar($argv[1] . $extension);

        for ($i = 1; $i <= 3; $i++) {
            $phar["file$i.txt"] = "content $i of $extension";
        }
    }
    PHP;
file_put_contents("$name.php", "<?php $make");
passthru(escapeshellarg(PHP_BINARY) . ' -n -d phar.readonly=0 ' . escapeshellarg("$name.php") . ' ' . escapeshellarg($name));
unlink("$name.php");

$coroutines = [];

foreach (['.phar', '.phar.tar', '.phar.zip'] as $extension) {
    for ($i = 1; $i <= 3; $i++) {
        $coroutines[] = spawn(static fn() => file_get_contents("phar://$name$extension/file$i.txt"));
    }
}

foreach ($coroutines as $coroutine) {
    echo await($coroutine), "\n";
}

?>
--CLEAN--
<?php
array_map(unlink(...), glob(sys_get_temp_dir() . '/async_phar_open_*'));
?>
--EXPECT--
content 1 of .phar
content 2 of .phar
content 3 of .phar
content 1 of .phar.tar
content 2 of .phar.tar
content 3 of .phar.tar
content 1 of .phar.zip
content 2 of .phar.zip
content 3 of .phar.zip
