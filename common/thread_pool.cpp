/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see CHANGELOG.TXT for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <advanced_config.h>
#include <pgm_base.h>
#include <thread_pool.h>

#include <atomic>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>

static thread_pool* tp = nullptr;
static bool         tp_owned = false;  // True if we created the thread pool ourselves

thread_pool& GetKiCadThreadPool()
{
    if( tp )
        return *tp;

    // If we have a PGM_BASE, use its thread pool
    if( PGM_BASE* pgm = PgmOrNull() )
    {
        tp = &pgm->GetThreadPool();
        tp_owned = false;
        return *tp;
    }

    // Otherwise, we are running in scripting or some other context where we don't have a PGM_BASE
    // so we need to create our own thread pool
    int num_threads = std::max( 0, ADVANCED_CFG::GetCfg().m_MaximumThreads );
    tp = new thread_pool( num_threads );
    tp_owned = true;

    return *tp;
}


void ParallelForIdle( int aCount, const std::function<void( int )>& aBody )
{
    if( aCount <= 0 )
        return;

    if( aCount == 1 )
    {
        aBody( 0 );
        return;
    }

    struct STATE
    {
        std::atomic<int>                  next{ 0 };
        std::atomic<int>                  done{ 0 };
        int                               count = 0;
        const std::function<void( int )>* body = nullptr;
        std::exception_ptr                exception;
        std::mutex                        mutex;
        std::condition_variable           finished;

        void Work()
        {
            for( int idx = next++; idx < count; idx = next++ )
            {
                try
                {
                    ( *body )( idx );
                }
                catch( ... )
                {
                    std::lock_guard<std::mutex> lock( mutex );
                    exception = std::current_exception();
                }

                if( ++done == count )
                {
                    std::lock_guard<std::mutex> lock( mutex );
                    finished.notify_all();
                }
            }
        }
    };

    // Shared with the helpers, as one that only gets to run after the caller has left must
    // still find the counters that tell it so.  The body is only called for an index that was
    // taken, which the caller waits for.
    std::shared_ptr<STATE> state = std::make_shared<STATE>();

    state->count = aCount;
    state->body = &aBody;

    thread_pool& pool = GetKiCadThreadPool();
    int          helpers = std::min<int>( aCount - 1, pool.get_thread_count() );

    for( int ii = 0; ii < helpers; ++ii )
    {
        pool.detach_task(
                [state]()
                {
                    if( state->next < state->count )
                        state->Work();
                },
                BS::pr::high );
    }

    state->Work();

    std::unique_lock<std::mutex> lock( state->mutex );
    state->finished.wait( lock, [&]() { return state->done >= state->count; } );

    if( state->exception )
        std::rethrow_exception( state->exception );
}


void InvalidateKiCadThreadPool()
{
    // If we own the thread pool (scripting context), delete it
    if( tp && tp_owned )
    {
        delete tp;
    }

    tp = nullptr;
    tp_owned = false;
}
