// SPDX-FileCopyrightText: Copyright 2026 Deformers PC port
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

/// Records the Vulkan commands of the thread that processes the game's graphics on another core.
/// The functions of the Vulkan dispatcher are replaced by ones that copy the arguments to a queue.
/// All others wait until the queue is empty, so that everything stays in order.
namespace Deformers::CommandThread {

/// Replaces the functions of the dispatcher, once it has those of the device.
void Install();

/// Commands from the calling thread go through the queue from now on.
void AttachThread();

/// Waits for the queued commands. Needed before others use a command buffer of this thread.
void Drain();

} // namespace Deformers::CommandThread
