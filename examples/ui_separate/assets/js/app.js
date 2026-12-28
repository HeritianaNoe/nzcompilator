    // JavaScript manokana: lasa mena ny total raha mihoatra ny 100
    nz.on(update => {
      document.getElementById('total').classList.toggle('text-bg-danger', update.total > 100);
    });
  