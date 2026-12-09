#include "tdl_event.h"

using namespace Tdl;

#if TDL_DEBUG
/* All the emitters, so that a receiver can check that none targets it
 * when it goes away. A function's static, so that it exists before the
 * first emitter whatever the order the program's objects are built in.
 */
static List<EventEmitter> &all_emitters()
{
	static List<EventEmitter> emitters;

	return emitters;
}
#endif

Tdl::EventReceiver::~EventReceiver()
{
#if TDL_DEBUG
	/* An emitter still targets this receiver */
	for (EventEmitter &e : all_emitters())
		TDL_ASSERT(e.m_target != this);
#endif
}

Tdl::EventEmitter::EventEmitter(EventReceiver *target)
	: m_target(target)
{
#if TDL_DEBUG
	/* Its ListNode takes it off the list when it is destroyed */
	all_emitters().add_tail(this);
#endif
}
