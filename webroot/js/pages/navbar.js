import { loadPage, allPages, allMiniPages } from './pageLoader.js'

/* INFO: The active page is marked by the `active` class on its navbar item; the icon
         tint and the indicator pill follow from it (see index.css / icons.css). */
function setActiveItem(page) {
  allMainPages().forEach((item) => {
    document.getElementById(`nav_item_${item}`).classList.toggle('active', item === page)
  })
}

function allMainPages() {
  return allPages.filter((page) => !allMiniPages.includes(page))
}

export function loadNavbar() {
  setActiveItem('home')
}

export function setNavbar(page) {
  /* INFO: Page loader may return false if the page is mini */
  if (allMiniPages.includes(page)) {
    allPages.forEach((item) => document.getElementById(`n_${item}`).removeAttribute('checked'))
    document.getElementById(`n_${page}`).setAttribute('checked', '')
    return
  }

  allPages.forEach((item) => document.getElementById(`n_${item}`).removeAttribute('checked'))

  document.getElementById(`n_${page}`).setAttribute('checked', '')
  setActiveItem(page)
}

export function whichCurrentPage() {
  for (const page of allPages) {
    if (document.getElementById(`n_${page}`).hasAttribute('checked')) return page
  }

  return null
}

document.querySelectorAll('[name=navbutton]').forEach((element) => {
  element.addEventListener('click', async (event) => {
    /* INFO: Keep radio state controlled by page loader to avoid UI desync under rapid taps. */
    event.preventDefault()

    const value = event.target.value

    /* INFO: Wait for page loader so fast clicks cannot race navbar state updates. */
    await loadPage(value)
  })
})
