// ABOUTME: Opt-in Vulkan instance layer for guests with pinned host mappings.
// ABOUTME: Let applications select staging copies by omitting external host import.
#include <vulkan/vk_layer.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>

struct instance {
    void *key;
    PFN_vkGetInstanceProcAddr get;
    PFN_vkDestroyInstance destroy;
    PFN_vkEnumerateDeviceExtensionProperties enumerate;
    struct instance *next;
};

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static struct instance *instances;

/* Physical devices share their parent instance's loader dispatch table. */
static void *dispatch_key(const void *handle)
{
    void *key;
    memcpy(&key, handle, sizeof key);
    return key;
}

static struct instance *lookup(const void *handle, int remove_entry)
{
    void *key = dispatch_key(handle);
    pthread_mutex_lock(&lock);
    struct instance **link = &instances;
    while (*link && (*link)->key != key)
        link = &(*link)->next;
    struct instance *entry = *link;
    if (entry && remove_entry)
        *link = entry->next;
    pthread_mutex_unlock(&lock);
    return entry;
}

static VkResult VKAPI_CALL create(const VkInstanceCreateInfo *info,
                                  const VkAllocationCallbacks *alloc,
                                  VkInstance *out)
{
    VkLayerInstanceCreateInfo *chain = (void *)info->pNext;
    while (chain && (chain->sType != VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO ||
                     chain->function != VK_LAYER_LINK_INFO))
        chain = (void *)chain->pNext;
    if (!chain || !chain->u.pLayerInfo)
        return VK_ERROR_INITIALIZATION_FAILED;

    PFN_vkGetInstanceProcAddr get = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;
    PFN_vkCreateInstance next = (PFN_vkCreateInstance)get(NULL, "vkCreateInstance");
    if (!next)
        return VK_ERROR_INITIALIZATION_FAILED;

    struct instance *entry = calloc(1, sizeof *entry);
    if (!entry)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    VkResult result = next(info, alloc, out);
    if (result != VK_SUCCESS) {
        free(entry);
        return result;
    }
    entry->key = dispatch_key(*out);
    entry->get = get;
    entry->destroy = (PFN_vkDestroyInstance)get(*out, "vkDestroyInstance");
    entry->enumerate = (PFN_vkEnumerateDeviceExtensionProperties)
        get(*out, "vkEnumerateDeviceExtensionProperties");
    pthread_mutex_lock(&lock);
    entry->next = instances;
    instances = entry;
    pthread_mutex_unlock(&lock);
    return VK_SUCCESS;
}

static void VKAPI_CALL destroy(VkInstance instance, const VkAllocationCallbacks *alloc)
{
    if (!instance)
        return;
    struct instance *entry = lookup(instance, 1);
    if (entry) {
        entry->destroy(instance, alloc);
        free(entry);
    }
}

static VkResult VKAPI_CALL enumerate(VkPhysicalDevice device, const char *layer,
                                     uint32_t *count, VkExtensionProperties *out)
{
    struct instance *entry = lookup(device, 0);
    if (!entry)
        return VK_ERROR_INITIALIZATION_FAILED;
    if (layer)
        return entry->enumerate(device, layer, count, out);

    /* Count and fill must describe the same filtered list, even for callers
     * that provide a smaller buffer and expect VK_INCOMPLETE. */
    uint32_t n = 0;
    VkResult result = entry->enumerate(device, NULL, &n, NULL);
    if (result != VK_SUCCESS || !n) {
        *count = 0;
        return result;
    }
    VkExtensionProperties *all = calloc(n, sizeof *all);
    if (!all)
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    result = entry->enumerate(device, NULL, &n, all);
    if (result == VK_SUCCESS || result == VK_INCOMPLETE) {
        uint32_t used = 0;
        for (uint32_t i = 0; i < n; i++) {
            if (!strcmp(all[i].extensionName, VK_EXT_EXTERNAL_MEMORY_HOST_EXTENSION_NAME))
                continue;
            if (out && used == *count) {
                result = VK_INCOMPLETE;
                break;
            }
            if (out)
                out[used] = all[i];
            used++;
        }
        *count = used;
    }
    free(all);
    return result;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance,
                                                                const char *name)
{
    if (!strcmp(name, "vkCreateInstance"))
        return (PFN_vkVoidFunction)create;
    if (!strcmp(name, "vkDestroyInstance"))
        return (PFN_vkVoidFunction)destroy;
    if (!strcmp(name, "vkEnumerateDeviceExtensionProperties"))
        return (PFN_vkVoidFunction)enumerate;
    struct instance *entry = instance ? lookup(instance, 0) : NULL;
    return entry ? entry->get(instance, name) : NULL;
}
