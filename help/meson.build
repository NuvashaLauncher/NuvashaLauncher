pages = import('fs').read('pages').strip().split('\n')
if find_program('itstool', required: false).found() or import('fs').read('LINGUAS').strip() != ''
  gnome.yelp(app_id, sources: pages)
else
  # English-only builds need no translation tools.
  foreach page : pages
    install_data('C' / page, install_dir: get_option('datadir') / 'help/C' / app_id)
  endforeach
endif
