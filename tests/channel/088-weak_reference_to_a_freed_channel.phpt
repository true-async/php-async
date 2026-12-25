--TEST--
Channel: weak references and the property table live as long as the object
--FILE--
<?php
/* The destructor of the object let go of them: too early when the object lives on, and never after a fatal error, when
 * no destructor runs. */
use Async\Channel;

final class Holder
{
    public ?Holder $self = null;

    public function __construct(public Channel $channel)
    {
        $this->self = $this;
    }

    public function __destruct()
    {
        $GLOBALS['kept'] = $this->channel;
    }
}

function check(string $name, WeakReference $reference, WeakMap $map): void
{
    $next = new Channel(1);
    echo "$name: ", get_debug_type($reference->get()), ', ', count($map), ' entries, the next channel has ',
        isset($map[$next]) ? 'the data of this one' : 'none', "\n";
}

/* The garbage collector destructs the channel too, but the destructor of its holder keeps it. */
$channel = new Channel(1);
get_object_vars($channel);
$before = WeakReference::create($channel);
$holder = new Holder($channel);
unset($channel, $holder);
gc_collect_cycles();
$foreign = array_map(static fn($i) => ['foreign' => $i], range(1, 10));
echo 'kept: ', count(get_object_vars($kept)), ' properties, the reference made before gives ',
    $before->get() === $kept ? 'the channel' : get_debug_type($before->get()), "\n";

$reference = WeakReference::create($kept);
$map = new WeakMap();
$map[$kept] = 1;
unset($kept);
check('dropped then', $reference, $map);

final class Value
{
    public function __destruct()
    {
        echo 'of a value that goes with the channel: ', get_debug_type($GLOBALS['reference']->get()), "\n";
    }
}

$channel = new Channel(1);
$channel->send(new Value());
$reference = WeakReference::create($channel);
unset($channel);

$held = new Channel(1);
$reference = WeakReference::create($held);
$map = new WeakMap();
$map[$held] = 1;
register_shutdown_function(static function () use ($reference, $map): void {
    unset($GLOBALS['held']);
    check('dropped after a fatal error', $reference, $map);
});
eval('interface A {} class B extends A {}');
?>
--EXPECTF--
kept: 0 properties, the reference made before gives the channel
dropped then: null, 0 entries, the next channel has none
of a value that goes with the channel: null

Fatal error: Class B cannot extend interface A in %s on line %d
dropped after a fatal error: null, 0 entries, the next channel has none
