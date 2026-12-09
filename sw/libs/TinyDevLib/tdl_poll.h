#ifndef _TDL_POLL_H
#define _TDL_POLL_H

/*
 * Poller & PollLoop.
 *
 * You use pollers by subclassing Poller, and providing a poll()
 * method. The poller is then attached to a PollLoop, and the application
 * calls the loop's poll() from its own main loop, which polls in turn
 * every attached Poller in the order they were attached.
 *
 * There can be several loops (typically one per core); the first one created
 * is the default, used when attach() is given no argument.
 *
 * A Poller may be destroyed, or detached, at any time, including by
 * another Poller's poll() while the loop is running: the loop keeps
 * track of the next one to poll. One attached during a pass is polled
 * from the next pass at the latest.
 */

#include "tdl_common.h"
#include "tdl_list.h"

namespace Tdl {

	class PollLoop;

	class Poller : private ListNode<Poller> {
		friend class List<Poller>;
		friend class PollLoop;

	public:
		virtual ~Poller() { detach(); }

		/* Attach to loop, nullptr for the default loop. Attaching a
		 * Poller that is already attached is a bug.
		 */
		void		attach(PollLoop *loop = nullptr);

		/* Detach from its loop, if attached */
		void		detach();

		virtual void	poll() = 0;

	protected:
		Poller() : m_loop(nullptr) { }

		Poller(const Poller &) = delete;
		Poller & operator = (const Poller &) = delete;

	private:
		PollLoop *	m_loop;
	};

	class PollLoop {
		friend class Poller;

	public:
		PollLoop();
		~PollLoop();

		PollLoop(const PollLoop &) = delete;
		PollLoop & operator = (const PollLoop &) = delete;

		static PollLoop *Default() { return s_def_loop; }
		void		set_default();

		/* Poll every attached Poller once */
		void		poll();

	private:
		static PollLoop *s_def_loop;

		List<Poller>	m_pollers;
		/* During poll(), the next Poller to poll */
		Poller *	m_next;
	};
};

#endif /* _TDL_POLL_H */
