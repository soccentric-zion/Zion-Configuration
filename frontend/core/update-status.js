// The last answer of the update service. While an install writes the root
// filesystem the device can be too busy to answer in time, so a missed answer
// then says nothing about the service.

const LOST_MISSES = 3;
const LOST_MS = 30000;

export const INSTALLING = {
    'verifying': 'Checking the signature',
    'preparing': 'Preparing the standby slot',
    'writing-rootfs': 'Writing the system',
    'writing-boot': 'Writing the kernel',
    'finalizing': 'Finishing',
};

export class UpdateStatus {
    constructor() {
        this.last = null; // the last real answer
        this.ordered = false; // the device took an install after that answer
        this.misses = 0;
        this.missedSince = 0;
    }

    installOrdered() { this.ordered = true; }

    /**
     * Takes one answer, or an unavailable status for a missed one, and returns
     * what to show: `status`, and `miss`, which is '' (up to date), 'waiting'
     * (`status` is the last known one of a running install) or 'lost' (the
     * same, but missing for too long). Without a running install a miss is
     * shown as it is.
     */
    take(status, now = Date.now()) {
        if (status.available) {
            this.last = status;
            this.ordered = false;
            this.misses = 0;
            return { status, miss: '' };
        }
        if (!this.last || !(this.ordered || this.last.phase in INSTALLING)) return { status, miss: '' };
        if (this.misses === 0) this.missedSince = now;
        this.misses += 1;
        const lost = this.misses >= LOST_MISSES && now - this.missedSince >= LOST_MS;
        return { status: this.last, miss: lost ? 'lost' : 'waiting' };
    }
}

// One for the whole page: the status strip and the update page share it, so
// that opening the update page during an install knows the progress at once.
export const updateStatus = new UpdateStatus();
