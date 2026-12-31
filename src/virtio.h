/* SPDX-License-Identifier: MIT */
/* Between virtio_device.c and the transport: virtio.c or virtio_pci.c. */
#ifndef LL_RUNTIME_VIRTIO_H
#define LL_RUNTIME_VIRTIO_H

#include <ll/virtio.h>

/* The device, ready for a driver, or NULL. The same one until its release. */
struct virtio_device *ll_virtio_find(void);
void ll_virtio_release(struct virtio_device *vdev);
/* Chooses among the features that the driver knows. It may still take some back. */
int ll_virtio_negotiate(struct virtio_device *vdev, u64 known);
/* Tells the device the final choice. */
int ll_virtio_accept(struct virtio_device *vdev);

#endif
